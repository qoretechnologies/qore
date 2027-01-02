/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreClassIntern.h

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

#ifndef _QORE_QORECLASSINTERN_H

#define _QORE_QORECLASSINTERN_H

#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include "qore/safe_dslist"
#include "qore/intern/DeclSeq.h"
#include "qore/intern/QoreDebugLiveCount.h"
#include "qore/intern/QoreTypeOwner.h"
#include "qore/intern/QoreClassParentRefs.h"
#include "qore/intern/QoreKeyCompare.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreLValue.h"
#include "qore/intern/qore_var_rwlock_priv.h"
#include "qore/intern/VRMutex.h"
#include "qore/QoreProgram.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/QoreParseTypeInfo.h"
#include "qore/vector_map"
#include "qore/vector_set"

#include <string_view>
#include <unordered_map>
#include <algorithm>
#include <atomic>
#include <optional>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define OTF_USER    CT_USER

#ifdef DEBUG
//! debug builds: the number of steps taken walking class hierarchies and member lists at parse time
/** Counts the steps whose number grew faster than the square of the depth of a deep hierarchy before issue #6106;
    read by the dbg_class_hierarchy_steps() test hook
*/
DLLLOCAL extern std::atomic<int64> qore_class_hierarchy_steps;
#define QORE_CLASS_HIERARCHY_STEP() qore_class_hierarchy_steps.fetch_add(1, std::memory_order_relaxed)
#else
#define QORE_CLASS_HIERARCHY_STEP()
#endif
#define OTF_BUILTIN CT_BUILTIN

#ifdef DEBUG
//! the parent class edges that the checks of the generic parent instantiations of classes have visited (qore#6423)
/** Read by the dbg_generic_parent_check_steps() debug hook, so that a test can require a bound on the steps of the
    checks independent of the timing
*/
DLLLOCAL extern std::atomic<int64> qore_generic_parent_check_steps;
//! the number of calls of the fast call paths that bound parameters on the thread's local variable stack
//! (instantiateFastCallParams()), in all threads, since the library was loaded: debug builds only, counted by
//! dbg_aot_stack_bound_calls(); a test takes the difference over its calls to show that a call took the fast entry (#8015)
DLLLOCAL extern std::atomic<int64> qore_aot_stack_bound_calls;
#define QORE_GENERIC_PARENT_CHECK_STEP() qore_generic_parent_check_steps.fetch_add(1, std::memory_order_relaxed)
//! the parent class edges that the walks of class hierarchies that set up a class have visited (qore#6499)
/** BCList::findInHierarchy(), BCList::addBaseClassesToSubclass(), the walks that build the inheritance lists of
    methods and the walk of the base class constructors of an object (qore#6513); read by the
    dbg_class_hierarchy_walk_steps() debug hook, so that a test can require a bound on the steps independent of the
    timing
*/
DLLLOCAL extern std::atomic<int64> qore_class_hierarchy_walk_steps;
#define QORE_CLASS_HIERARCHY_WALK_STEP() qore_class_hierarchy_walk_steps.fetch_add(1, std::memory_order_relaxed)
#else
#define QORE_GENERIC_PARENT_CHECK_STEP()
#define QORE_CLASS_HIERARCHY_WALK_STEP()
#endif

// cannot use vector_map here for performance reasons with method lookups
#ifdef HAVE_QORE_HASH_MAP
#include <qore/hash_map_include.h>
#include "qore/intern/xxhash.h"
#include "qore/intern/QoreNeverDestroyed.h"

typedef HASH_MAP<std::string, QoreMethod*> hm_method_t;
#else
typedef std::map<std::string, QoreMethod*> hm_method_t;
#endif

// forward reference to private class implementation
class qore_class_private;
// the budgets of the destructors of an object (qore_thread_intern.h)
class QoreObjectDestructorBudgets;

//! the kinds of the gate methods of a class, which the subclasses of a class inherit (qore#9375)
enum QoreGateKind : unsigned char {
    QGK_METHOD_GATE = 0,            //!< methodGate()
    QGK_MEMBER_GATE = 1,            //!< memberGate()
    QGK_MEMBER_NOTIFICATION = 2,    //!< memberNotification()
    QGK_NUM = 3,                    //!< the number of kinds
};

//! returns the methods of a method map in the order in which they were declared (issue #7169)
/** The iteration order of the map itself is not defined: see qore_method_private::decl_seq
*/
DLLLOCAL std::vector<QoreMethod*> qore_methods_in_declaration_order(const hm_method_t& m);

//! the class context given for a method call that has none, unlike nullptr, with which the call takes the class context
//! of the code that makes it (see CodeEvaluationHelper::findVariantImpl())
/** A call reference created with no class context passes it, so that a call of it selects only the public variants of
    its method wherever it is called.  It is never dereferenced: the functions that take a class context for a method
    call convert it to nullptr with qore_given_class_ctx() where they use the class context
*/
DLLLOCAL inline const qore_class_private* qore_no_class_ctx() {
    return reinterpret_cast<const qore_class_private*>(static_cast<uintptr_t>(1));
}

//! returns the class context given for a method call, or nullptr for qore_no_class_ctx()
DLLLOCAL inline const qore_class_private* qore_given_class_ctx(const qore_class_private* cctx) {
    return cctx == qore_no_class_ctx() ? nullptr : cctx;
}

// the source Program of a class taken for a frame; see CodeContextHelperBase
struct QoreClassSourceProgramInfo;

// enters the Program of a class for its constructors and member initializers (lib/QoreClass.cpp)
class QoreImplicitConstructorProgramHelper;

//! Holds the stack-allocated entry of a declaring Program for member initializers (qore#9404);
//! avoids per-creation heap allocation while keeping QoreImplicitConstructorProgramHelper private to lib/QoreClass.cpp
class QoreMemberInitProgramHolder {
public:
    DLLLOCAL QoreMemberInitProgramHolder() = default;

    DLLLOCAL ~QoreMemberInitProgramHolder() {
        if (active) {
            destroy();
        }
    }

    DLLLOCAL QoreMemberInitProgramHolder(const QoreMemberInitProgramHolder&) = delete;
    DLLLOCAL QoreMemberInitProgramHolder& operator=(const QoreMemberInitProgramHolder&) = delete;

    DLLLOCAL void reset() {
        if (active) {
            destroy();
        }
    }

    //! Sized for QoreImplicitConstructorProgramHelper; verified by static_assert in lib/QoreClass.cpp
    static constexpr size_t StorageSize = 512;
    static constexpr size_t StorageAlign = alignof(std::max_align_t);

private:
    friend int qore_enter_program_for_member_init(QoreMemberInitProgramHolder& h, QoreProgram* pgm,
            ExceptionSink* xsink);
    friend int qore_enter_program_for_member_init_checked(QoreMemberInitProgramHolder& h, QoreProgram* pgm,
            ExceptionSink* xsink);
    friend class qore_class_private;

    alignas(StorageAlign) unsigned char storage[StorageSize];
    bool active = false;

    DLLLOCAL void destroy();
};

//! enters \a pgm with \a h for the code of the member initializers of a declaration of it (a hashdecl, or a member
//! whose default value the reflection API evaluates), as the member initializers of a class enter the class's Program
//! (qore_class_private::enterProgramForMemberInit(), qore#9153), unless the thread runs in it with its options
//! already
/** The initializers are the code of the Program that declares them, whatever the code that creates the hash or
    evaluates the default value: the call Program context, the override of a call of module code (for a sandboxed
    caller, its restrictions) and the Program's runtime parse options are those of a call of the Program's code.

    @param h the holder of the entry, which leaves the Program when it is reset or destroyed
    @param pgm the Program, which the caller keeps from being deleted while \a h holds it
    (QoreDeclaringProgramHelper)
    @param xsink for an exception raised entering the Program; not null

    @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int qore_enter_program_for_member_init(QoreMemberInitProgramHolder& h, QoreProgram* pgm,
        ExceptionSink* xsink);

//! Like qore_enter_program_for_member_init(), when the caller has already verified that the thread is not running in
//! \a pgm with its options (qore#9404)
DLLLOCAL int qore_enter_program_for_member_init_checked(QoreMemberInitProgramHolder& h, QoreProgram* pgm,
        ExceptionSink* xsink);

#ifdef DEBUG
//! the parent class edges that the lookups of the parameterized base types of classes have visited (qore#6449)
/** Read by the dbg_param_class_check_steps() debug hook, so that a test can require a bound on the steps of the
    run-time checks of objects against parameterized class types independent of the timing
*/
DLLLOCAL extern std::atomic<int64> qore_param_class_check_steps;
#define QORE_PARAM_CLASS_CHECK_STEP() qore_param_class_check_steps.fetch_add(1, std::memory_order_relaxed)
#else
#define QORE_PARAM_CLASS_CHECK_STEP()
#endif

//! True once the code of a Program in the process is sandboxed (qore_program_private::sandboxed was set); never
//! cleared
/** The gate of the rules that only sandboxed code is subject to (qore_sandbox_owner_rules_active()): the ownership of
    the objects that sandboxed code creates, the deletion of objects and the reads of whole objects without a class
    context.  Set before the Program's flag, so that code that finds the flag finds this set too.
*/
DLLLOCAL extern std::atomic<bool> qore_sandboxed_code_present;

//! Creates the manager that denies every policy access, which the policy lookup of code that a policy governs and
//! whose policy cannot be resolved takes (issue #6942), if it does not exist yet (qore#8286)
/** Called before the gate of sandboxed code (qore_sandboxed_code_present) is opened (see
    qore_program_private::setSandboxedFlag()), so that the gate is never open without the manager and the lookup,
    which runs inside a policy check, never allocates; not at library initialization: the constructor of a manager
    marks the process as one that has sandboxed code, which would take the fast paths of trusted code from every
    process (qore#7374), so it is created only once a manager of the application exists.  Race-free: concurrent
    callers keep one manager.

    @throw std::bad_alloc the manager cannot be created; nothing is changed, and the gate must not be opened
*/
DLLLOCAL void qore_sandbox_prepare_deny_all();

//! Returns true if the manager created by qore_sandbox_prepare_deny_all() exists
DLLLOCAL bool qore_sandbox_deny_all_exists();

#ifdef DEBUG
//! Makes qore_sandbox_prepare_deny_all() fail with std::bad_alloc in the current thread if the manager does not exist
//! yet (a debug hook; qore#8286); returns the old value
DLLLOCAL bool qore_sandbox_dbg_set_deny_all_fails(bool fail);
#endif

//! True once the code of a Program in the process is sandboxed (as qore_sandboxed_code_present) or a class exists whose
//! source Program restricted a functional domain that a host grant lends (the file system, the network, external
//! information; qore#8007); never cleared
/** Read without ordering by the hot paths that the owner rules of the non-public members and methods of objects hook
    (qore_sandboxed_code_active(), qore_owner_rules_active()) before anything else of the rules is looked at
    (qore#6842, qore#7033, qore#7102, qore#8007): a process in which no code is sandboxed and no such class exists pays
    a load and a branch for an access of a non-public member or method of another object than self, and nothing for
    one of self.  Set by setSandboxedFlag() before the Program's flag, by a class that takes a lent-domain gate that is
    set (qore_program_lent_gate(), as it is constructed), and by a Program that may have classes before it sets their
    gate (SyncParseOptions::openLentGate()), so that code that finds them finds this set too; a Program whose options
    restrict a lent domain but that declares no class does not set it.
*/
DLLLOCAL extern std::atomic<bool> qore_owner_rules_present;

//! Returns true if the parse options of the Program restrict a functional domain that a host grant lends (the file
//! system, the network or external information; qore#8007)
DLLLOCAL bool qore_program_restricts_lent_domain(const QoreProgram* pgm);

//! Returns true if the Program is that of a user module (see Function.h; declared here for
//! qore_class_private::deleteClassData(), qore#9252)
DLLLOCAL bool qore_program_is_module(const QoreProgram* pgm);

//! Copies the IDs of the Programs that created the Program (qore_program_private::creator_ids; qore#9252)
/** @param pgm the Program
    @param ids the IDs; empty if no Program created it, or if there is no memory for the copy
*/
DLLLOCAL void qore_program_get_creators(const QoreProgram* pgm, std::vector<qore_program_id_t>& ids) noexcept;

//! Returns the lent-domain gate of the classes of the Program (qore_class_private::lent_gate), or nullptr for no
//! Program (qore#8007)
/** The gate is shared by the options of the Program (SyncParseOptions::lent_gate), which set it before they publish
    options that restrict a lent domain, and by every class whose source Program it is, which keeps it after the
    Program has released the class
*/
DLLLOCAL std::shared_ptr<std::atomic<bool>> qore_program_lent_gate(const QoreProgram* pgm);

//! Returns true if the owner rules of the non-public members and methods of objects can apply to the code of the
//! current class context of the thread (runtime_get_class()); see qore_owner_rules_active()
/** Out of line and cold: called by qore_sandboxed_code_active() only once the process-wide gate is open
*/
DLLLOCAL bool qore_owner_rules_active_for_context();

//! Returns true if the owner rules of the non-public members and methods of objects can apply to the code of the
//! current class context of the thread: the gate of the owner rules for the hooks that take no class context
/** A plain load (relaxed) and a test that is predicted not taken while no code in the process is sandboxed and no
    class exists whose source Program restricted a lent domain (qore_owner_rules_present; qore#6842, qore#7033,
    qore#7102): the code of the rules is in functions of their own (out of line and cold).  Once such a class exists
    and no code is sandboxed, the gate is the class's (qore#8007): only the code of a class whose source Program ever
    restricted a lent domain is subject to the rules, as the rule of objects with lent state decides from the class's
    own Program (qore_object_private::lentStateDeniedIntern()), so that the code of the other classes does not take
    the checked paths; while code is sandboxed, every class is.  The hooks that call it decide with the class context
    of the thread (the code that makes the call or the access, before the call switches to the class context of the
    method)
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_sandboxed_code_active() {
    return __builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
        && qore_owner_rules_active_for_context();
}

//! As qore_sandboxed_code_active(), for the code of the class \a class_ctx (qore#8007)
/** Defined after qore_class_private
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_owner_rules_active(const qore_class_private* class_ctx);

//! Returns true once code in the process is sandboxed (qore_sandboxed_code_present): the gate of the rules that only
//! sandboxed code is subject to (the ownership of objects, deletions, the reads of whole objects without a class
//! context; qore#6842, qore#7033)
static inline bool qore_sandbox_owner_rules_active() {
    return __builtin_expect(qore_sandboxed_code_present.load(std::memory_order_relaxed), 0);
}

//! True once a sandbox manager has been created or the code of a Program has been marked sandboxed in the process;
//! never cleared (qore#7374)
/** Set with release ordering by qore_note_sandbox_seen(), which the constructor of QoreSandboxManager (the only one)
    and qore_program_private::setSandboxedFlag() call before the manager or the Program's mark can be seen by other
    code: while it is not set, no sandbox manager exists and no Program is sandboxed, so no code is sandboxed or
    governed by a sandbox, and the checks that classify the calling code (qore_caller_sandbox_state_intern() and the
    lookups of the governing sandbox managers) answer at once with what they answer for code that no sandbox governs.
    Read with acquire ordering by qore_sandbox_seen().  See design/sandbox-trusted-fast-path.md.
*/
DLLLOCAL extern std::atomic<bool> qore_sandbox_seen_flag;

//! Returns true once a sandbox manager has been created or a Program has been marked sandboxed (qore#7374)
/** An acquire load: a thread that finds a sandbox manager or a sandboxed Program (through any synchronization) finds
    the flag set in its later reads; a thread that finds the flag not set gets the answers of the checks as they were
    when no sandbox existed (see qore_sandbox_seen_flag).  The layout favors the fast path, which is what the flag is
    for: a process with a sandbox takes the branch
*/
static inline bool qore_sandbox_seen() {
    return __builtin_expect(qore_sandbox_seen_flag.load(std::memory_order_acquire), 0);
}

//! Sets qore_sandbox_seen_flag (release); called by the constructor of QoreSandboxManager and by
//! qore_program_private::setSandboxedFlag() (qore#7374)
DLLLOCAL void qore_note_sandbox_seen();

#ifdef DEBUG
//! Counts a call of qore_program_private::setSandboxedFlag() (debug builds, tests; qore#7374)
DLLLOCAL void qore_dbg_sandbox_mark_counted();

//! Returns true once qore_dbg_sandbox_seen_clear() has cleared qore_sandbox_seen_flag in the process with the
//! exemption (debug builds, tests; qore#7374): the invariant that QORE_ASSERT_SANDBOX_SEEN() checks is then broken on
//! purpose
DLLLOCAL bool qore_dbg_sandbox_seen_was_cleared();

//! the number of calls of user constructors made on the direct path (UserConstructorVariant::evalDirectConstructor()),
//! which a test reads with dbg_direct_user_constructor_calls() (debug builds; qore#8601); hidden like every debug hook
DLLLOCAL extern std::atomic<int64_t> qore_dbg_direct_user_constructor_calls;
#endif

//! Asserts the invariant of qore_sandbox_seen_flag in debug builds: the flag is set while a sandbox manager exists
//! and once a Program is marked sandboxed
/** The trusted-only fast paths (qore#7374) and the fail-closed policy lookups (issue #6942) rest on it: the policy
    lookups refuse only the code of a Program that has a sandbox manager, and every manager sets the flag in its
    constructor before it can be published, so a fast path that answers while the flag is not set never answers for
    code that a lookup would refuse; the classification of the calling code answers that the code is trusted while
    the flag is not set, as qore_program_private::setSandboxedFlag() sets it before it marks a Program sandboxed.
    Used where a manager is created or found and where a Program is marked or found sandboxed; nothing in release
    builds.  A process whose flag a test cleared (qore_dbg_sandbox_seen_clear() with the exemption) breaks the
    invariant on purpose and is exempt.  See design/sandbox-trusted-fast-path.md

    @param site a string literal that names the check, which the message of a failed assertion shows
*/
#ifdef DEBUG
#define QORE_ASSERT_SANDBOX_SEEN(site) assert((qore_sandbox_seen() || qore_dbg_sandbox_seen_was_cleared()) && site)
#else
#define QORE_ASSERT_SANDBOX_SEEN(site)
#endif

//! Process-wide epoch incremented whenever a callable method table changes or a class or hashdecl is destroyed
/** A dispatch cache keyed by class, hashdecl or type pointers matches only entries made in the current epoch: the
    increment at destruction makes every entry naming the destroyed metadata stale before its memory can be reused
    for another class.
*/
DLLLOCAL uint64_t qore_get_method_dispatch_epoch();

//! Increments the epoch returned by qore_get_method_dispatch_epoch()
DLLLOCAL void qore_bump_method_dispatch_epoch();

//! Returns the address of the epoch returned by qore_get_method_dispatch_epoch(), which JIT code reads inline
DLLLOCAL const std::atomic<uint64_t>* qore_get_method_dispatch_epoch_addr();

//! Returns a new process-unique class instance serial number; never 0 and never reused
/** Private hashdecls and enums take their serial numbers from the same sequence, so no two classes, hashdecls or
    enums ever have the same serial number; see qore_get_type_identity_serial()
*/
DLLLOCAL uint64_t qore_get_next_class_instance_serial();

// map from abstract signature to variant for fast tracking of abstract variants
//typedef vector_map_t<const char*, MethodVariantBase*> vmap_t;
// must be a map to support deletion while iterating
typedef std::map<const char*, MethodVariantBase*, ltstr> vmap_t;

struct AbstractMethod {
    // committed abstract methods from this class and parent classes
    vmap_t vlist;
    // abstract methods to be removed
    vmap_t pending_save;
    // flag if there are new entries in vlist to check
    bool check_parse = false;
    // use relaxed method signature matching
    bool relaxed_match;

    DLLLOCAL AbstractMethod(bool relaxed_match) : relaxed_match(relaxed_match) {
    }

    DLLLOCAL AbstractMethod(const AbstractMethod& old);

    DLLLOCAL ~AbstractMethod();

    //! adds the pending and the saved variants of \a old to this empty method, each with a reference of its own
    //! (qore#7702); on an exception, the variants added are released by the destructor
    DLLLOCAL void copyFullFrom(const AbstractMethod& old);

    //! merges the abstract variants of the parent class's method \a m of the same name during parse initialization
    /** A concrete variant of the class's own method \a f (if any) implements the parent class's variant with its
        signature, whether the class has the abstract method already or not (qore#7330)
    */
    DLLLOCAL void parseMergeBase(const AbstractMethod& m, MethodFunctionBase* f, bool committed = false);

    DLLLOCAL void parseAdd(MethodVariantBase* v);

    DLLLOCAL void parseOverride(MethodVariantBase* v);

    //! keys again the variants whose keys are not their current abstract signatures, making those of the class
    //! \a qc's own variants from their resolved types (qore#7331)
    DLLLOCAL void parseResolveSignatures(const qore_class_private& qc);

    // delete/purge all saved variants in the pending_save list, returns 0 if the AbstractMethod still has abstract
    // variants, -1 if not and therefore can be removed from the map
    DLLLOCAL int parseCommit();

    // noop: parsing can happen once and either succeeds or fails
    DLLLOCAL void parseRollback() {
    }

    DLLLOCAL static void checkAbstract(const char* cname, const char* mname, vmap_t& vlist, QoreStringNode*& desc);

    DLLLOCAL void add(MethodVariantBase* v);
    DLLLOCAL void override(MethodVariantBase* v);

    DLLLOCAL bool empty() const {
        return vlist.empty();
    }
};

// cannot be a vector map to support deletion while iterating with the map API
#ifdef HAVE_QORE_HASH_MAP
typedef HASH_MAP<std::string, AbstractMethod*> amap_t;
#else
typedef std::map<std::string, AbstractMethod*> amap_t;
#endif

struct AbstractMethodMap : amap_t {
    DLLLOCAL AbstractMethodMap(const AbstractMethodMap& old) : relaxed_match(old.relaxed_match) {
        // the destructor does not run if the constructor fails: the methods copied are freed here (qore#7708)
        try {
            for (auto& i : old) {
                assert(!i.second->vlist.empty());
                QORE_CLASS_COPY_FAULT_POINT();
                std::unique_ptr<AbstractMethod> m(new AbstractMethod(*(i.second)));
                insert(amap_t::value_type(i.first, m.get()));
                m.release();
            }
        } catch (...) {
            for (auto& i : *this) {
                delete i.second;
            }
            clear();
            throw;
        }
    }

    DLLLOCAL AbstractMethodMap() {
    }

    DLLLOCAL ~AbstractMethodMap() {
        for (auto& i : *this) {
            delete i.second;
        }
    }

    //! copies the abstract methods of \a old, with their saved variants and their empty methods, into this empty map
    //! (qore#7702): the map in which the abstract methods of a published class are completed; on an exception, the
    //! methods added are freed by the destructor
    DLLLOCAL void copyFullFrom(const AbstractMethodMap& old);

    DLLLOCAL AbstractMethod* findMethod(const std::string& name) {
        amap_t::iterator i = find(name);
        return i == end() ? nullptr : i->second;
    }

    // adds a pending abstract variant if it doesn't already exist
    DLLLOCAL void parseAddAbstractVariant(const char* name, MethodVariantBase* f);

    DLLLOCAL void parseOverrideAbstractVariant(const char* name, MethodVariantBase* f);

    //! makes the keys of the class \a qc's own abstract variants from their resolved types (qore#7331)
    /** Called when the class is initialized, after its signatures have been resolved and before the abstract
        variants of its parent classes are merged, so that a declaration has the same key as one with the same
        signature of a class that was loaded from an AOT image, whose signatures are resolved; the variants that the
        class was given by a parent class before the parent class made their keys again are keyed again as well
    */
    DLLLOCAL void parseResolveSignatures(const qore_class_private& qc);

    // adds a committed abstract variant if it doesn't already exist
    DLLLOCAL void addAbstractVariant(const char* name, MethodVariantBase* f);

    // adds a committed non-abstract variant
    DLLLOCAL void overrideAbstractVariant(const char* name, MethodVariantBase* f);

    DLLLOCAL void parseCommit() {
        for (amap_t::iterator i = begin(), e = end(); i != e;) {
            if (i->second->parseCommit()) {
                //printd(5, "AbstractMethodMap::parseCommit() removing abstract ???::%s()\n", i->first.c_str());
                delete i->second;
                erase(i++);
                continue;
            }
            ++i;
        }
    }

    DLLLOCAL void parseRollback() {
        for (auto& i : *this)
            i.second->parseRollback();
    }

    //! installs the concrete variants of the parent classes for the class's abstract variants
    /** Sets qore_class_private::abstract_method_created if it creates a method in the class (qore#7307).

        @return true if concrete variants were installed on a method of the class, created or existing (qore#7425)
    */
    DLLLOCAL bool parseInit(qore_class_private& qc, BCList* scl);

    //! drops the abstract variants inherited from the parent classes that none of them has pending any more
    /** Called when the abstract variants of the parent classes have been resolved (qore_class_private::
        parseResolveAbstract()): the variants of the parent classes are merged to the class before that
        (qore_class_private::parseInitPartialIntern()), so that a variant that a parent class implements itself, with
        a variant of one of its own parent classes, would stay pending in the class and be implemented again there, by
        the first concrete variant of its whole hierarchy (qore#7206)
    */
    DLLLOCAL void parseDropResolvedInParents(const qore_class_private& qc, const BCList& scl);

    // runtime version of parseInit() for classes created dynamically (e.g., JNI classes)
    //! returns the number of times that it incremented the generation of the class (qore#7993): once if it resolved a
    //! variant (and possibly created a method), otherwise 0
    DLLLOCAL unsigned runtimeInit(qore_class_private& qc, BCList* scl);

    DLLLOCAL QoreStringNode* checkAbstract(const char* cname) const;

    // we check if there are any abstract method variants still in the committed lists
    DLLLOCAL void parseCheckAbstractNew(const QoreProgramLocation* loc, const char* name) const;

    // we check if there are any abstract method variants in the class at runtime (for use with exec-class)
    DLLLOCAL int runtimeCheckInstantiateClass(const char* name, ExceptionSink* xsink) const;

    // use relaxed matching
    bool relaxed_match = false;
};

class SignatureHash;

static inline const char* privpub(ClassAccess access) {
   return access == Public
      ? "public"
      : (access == Private
        ? "private"
        : (access == Internal ? "private:internal" : "inaccessible"));
}

// forward reference for base class (constructor) argument list
class BCAList;
// forward reference for base class list
class BCList;
// forward reference for base class (constructor) evaluated argument list
class BCEAList;

class MethodVariantBase : public AbstractQoreFunctionVariant {
protected:
    const QoreMethod* qmethod = nullptr;    // pointer to method that owns the variant
    ClassAccess access;                     // variant access code
    bool final;                             // is the variant final or not
    bool abstract;                          // is the variant abstract or not
    bool const_method;                      // true for const-qualified instance methods
    bool is_override;                       // true for @override-qualified instance methods (qore#8386)
    // the abstract signature, only set for abstract method variants; the abstract variant maps keep pointers to it
    // as their keys, so neither string is changed once it is set (qore#7331)
    std::string asig;
    // the abstract signature made again from the resolved types if asig was made from the parse types
    std::string resolved_asig;
    bool asig_set = false;                  // asig has been made
    bool asig_resolved = false;             // the abstract signature is made from the resolved types (qore#7331)
    bool asig_remade = false;               // resolved_asig has been made

public:
    // if %broken-varargs is set, add QCF_USES_EXTRA_ARGS to abstract methods by default as derived methods could use
    // extra arguments
    DLLLOCAL MethodVariantBase(ClassAccess n_access, bool n_final, int64 n_flags, bool n_is_user = false,
            bool n_is_abstract = false, bool n_const_method = false, bool n_is_override = false) :
            AbstractQoreFunctionVariant(n_flags |
                (n_is_abstract && (getProgram()->getParseOptions() & PO_BROKEN_VARARGS)
                    ? QCF_USES_EXTRA_ARGS
                    : 0
                ), n_is_user), access(n_access), final(n_final), abstract(n_is_abstract),
                const_method(n_const_method), is_override(n_is_override) {
    }

    DLLLOCAL bool isAbstract() const {
        return abstract;
    }

    DLLLOCAL bool isPrivate() const {
        return access > Public;
    }

    DLLLOCAL ClassAccess getAccess() const {
        return access;
    }

    DLLLOCAL bool isFinal() const {
        return final;
    }

    //! returns true if no other variant can be called in place of this one by a call that resolved it at parse time
    /** A final variant cannot be overridden; a \c private:internal variant that is not abstract is called by its own
        class only and always as it is, also on an object of a subclass that declares a method of the same name (an
        unqualified self call and a call on another object alike), so a call of it can be made directly (qore#7798);
        an abstract one is implemented by subclasses
    */
    DLLLOCAL bool isNonOverridable() const {
        return final || (access == Internal && !abstract);
    }

    DLLLOCAL bool isConstMethod() const {
        return const_method;
    }

    DLLLOCAL bool isOverride() const {
        return is_override;
    }

    DLLLOCAL virtual bool isMethodSynchronized() const {
        return false;
    }

    DLLLOCAL virtual const MethodVariantBase* getMethodVariantBase() const override {
        return this;
    }

    //! Returns true when this method variant can use a fast call entry.
    //! @param allow_type_parameters allow a separately validated concrete specialization
    DLLLOCAL bool isStaticallyFastMethodCallEligible(bool allow_type_parameters = false) const {
        const UserVariantBase* uvb = getUserVariantBase();
        return uvb && uvb->isStaticallyFastCallEligible(allow_type_parameters)
            && !isMethodSynchronized();
    }

    DLLLOCAL void clearAbstract() {
        assert(abstract);
        abstract = false;
    }

    DLLLOCAL void setMethod(QoreMethod* n_qm) {
        qmethod = n_qm;
    }

    DLLLOCAL void setNormalUserMethod(QoreMethod* n_qm, LocalVar* selfid) {
        setMethod(n_qm);
        UserVariantBase* uvb = getUserVariantBase();
        // Only set selfid if the variant doesn't already have one
        // (e.g., from AOT deserialization via setupFromAOTMetadata)
        if (!uvb->getUserSignature()->getSelfId()) {
            uvb->setSelfId(selfid);
            assert(selfid);
            assert(selfid->getTypeInfo());
            assert(QoreTypeInfo::getUniqueReturnClass(selfid->getTypeInfo()));
        }
    }

    DLLLOCAL const QoreMethod* method() const {
        assert(qmethod);
        return qmethod;
    }

    DLLLOCAL const QoreClass* getClass() const override {
        return qmethod->getClass();
    }

    //! returns the abstract signature of the variant, the key of the abstract variants of its signature
    /** see AbstractFunctionSignature::addAbstractSignatureKey(); the abstract variant maps (vmap_t) keep the returned
        pointer as the key of the variant
    */
    DLLLOCAL const char* getAbstractSignature();

    //! returns true if the abstract signature was made from the parse types of a signature not yet resolved
    DLLLOCAL bool hasParseAbstractSignature() const {
        return asig_set && !asig_resolved;
    }

    //! resolves the signature and makes the abstract signature again from its resolved types (qore#7331)
    /** The abstract signature made from the parse types stays valid, as the abstract variant maps of subclasses
        initialized meanwhile can have it as a key; they are keyed again (AbstractMethod::parseResolveSignatures())
    */
    DLLLOCAL void parseResolveAbstractSignature();

    DLLLOCAL const qore_class_private* getClassPriv() const;

    DLLLOCAL MethodVariantBase* ref() {
        ROreference();
        return this;
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }
};

#define METHVB(f) (reinterpret_cast<MethodVariantBase*>(f))
#define METHVB_const(f) (reinterpret_cast<const MethodVariantBase*>(f))

class MethodVariant : public MethodVariantBase {
public:
    DLLLOCAL MethodVariant(ClassAccess n_access, bool n_final, int64 n_flags, bool n_is_user = false,
            bool is_abstract = false, bool n_const_method = false, bool n_is_override = false)
            : MethodVariantBase(n_access, n_final, n_flags, n_is_user, is_abstract, n_const_method, n_is_override) {
    }
    DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const = 0;
    DLLLOCAL virtual QoreValue evalLexicalMethod(QoreObject* self, CodeEvaluationHelper& ceh,
            ExceptionSink* xsink) const {
        return evalMethod(self, ceh, xsink);
    }
    DLLLOCAL virtual QoreValue evalPseudoMethod(const QoreValue n, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const {
        assert(false);
        return QoreValue();
    }
};

#define METHV(f) (reinterpret_cast<MethodVariant*>(f))
#define METHV_const(f) (reinterpret_cast<const MethodVariant*>(f))

class BuiltinConstructorValueVariant;
class UserConstructorVariant;

class ConstructorMethodVariant : public MethodVariantBase {
protected:
    // evaluates base class constructors and initializes members
    DLLLOCAL int constructorPrelude(const QoreClass &thisclass, CodeEvaluationHelper& ceh, QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    DLLLOCAL int constructorPrelude(LexicalSemanticPolicy policy, const QoreClass &thisclass, CodeEvaluationHelper& ceh, QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL int constructorPreludeImpl(LexicalSemanticPolicy policy, const QoreClass &thisclass, CodeEvaluationHelper& ceh, QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const {
        return constructorPreludeImpl<Lexical>(policy, thisclass, ceh.getRuntimeConfig(), self, bcl, bceal, xsink);
    }

    //! as above, with the runtime configuration of the call
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int constructorPreludeImpl(LexicalSemanticPolicy policy, const QoreClass &thisclass, RuntimeConfig& rc, QoreObject* self, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

public:
    DLLLOCAL ConstructorMethodVariant(ClassAccess n_access, int64 n_flags, bool n_is_user = false) : MethodVariantBase(n_access, false, n_flags, n_is_user) {
    }
    DLLLOCAL virtual const BCAList* getBaseClassArgumentList() const = 0;
    //! Returns whether construction completed, before releasing its arguments (#6086).
    /** A true result can accompany an exception from parameter or argument cleanup.  In that case the completed
        object must be released normally, rather than obliterated as a partially constructed object.
    */
    DLLLOCAL virtual bool evalConstructor(const QoreClass &thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const = 0;
    DLLLOCAL virtual bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self,
        CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const = 0;

    //! returns the variant if it is a builtin constructor that ConstructorMethodFunction::evalConstructor() can call
    //! without a CodeEvaluationHelper when it is called without arguments (qore#7336), otherwise nullptr
    DLLLOCAL virtual const BuiltinConstructorValueVariant* getDirectBuiltinConstructor() const {
        return nullptr;
    }

    //! returns the variant if it is a user constructor that ConstructorMethodFunction::evalConstructor() can call
    //! without a CodeEvaluationHelper (qore#7336), otherwise nullptr
    DLLLOCAL virtual const UserConstructorVariant* getDirectUserConstructor() const {
        return nullptr;
    }
};

#define CONMV(f) (reinterpret_cast<ConstructorMethodVariant*>(f))
#define CONMV_const(f) (reinterpret_cast<const ConstructorMethodVariant*>(f))

class DestructorMethodVariant : public MethodVariantBase {
protected:
public:
    DLLLOCAL DestructorMethodVariant(bool n_is_user = false) : MethodVariantBase(Public, false, QCF_NO_FLAGS, n_is_user) {
    }

    DLLLOCAL virtual void evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
            ExceptionSink* xsink) const = 0;
};

#define DESMV(f) (reinterpret_cast<DestructorMethodVariant*>(f))
#define DESMV_const(f) (reinterpret_cast<const DestructorMethodVariant*>(f))

class CopyMethodVariant : public MethodVariantBase {
protected:
public:
    DLLLOCAL CopyMethodVariant(ClassAccess n_access, bool n_is_user = false)
            : MethodVariantBase(n_access, false, QCF_NO_FLAGS, n_is_user) {
    }

    //! Runs the copy methods of the base classes and then the copy method
    /** @return true if the copy method ran to its end: a later exception, raised when its arguments are released, does
        not make the copy an incomplete one (see qore_class_private::execCopyImpl())
    */
    DLLLOCAL virtual bool evalCopy(const QoreClass &thisclass, QoreObject* self, QoreObject* old,
            CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const = 0;

    // User copy bodies keep their declaration's entry; builtin copies explicitly forward the caller's policy.
    DLLLOCAL virtual bool evalLexicalCopy(LexicalSemanticPolicy policy, const QoreClass& thisclass,
            QoreObject* self, QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const {
        return evalCopy(thisclass, self, old, ceh, scl, xsink);
    }
};

#define COPYMV(f) (reinterpret_cast<CopyMethodVariant*>(f))
#define COPYMV_const(f) (reinterpret_cast<const CopyMethodVariant*>(f))

class UserMethodVariant : public MethodVariant, public UserVariantBase {
protected:
    bool synchronized;

public:
    DLLLOCAL UserMethodVariant(ClassAccess n_access, bool n_final, StatementBlock* b, int n_sig_first_line,
            int n_sig_last_line, QoreValue params, RetTypeInfo* rv, bool synced, int64 n_flags, bool is_abstract,
            bool n_const_method = false, bool n_is_override = false)
            : MethodVariant(n_access, n_final, n_flags, true, is_abstract, n_const_method, n_is_override),
            UserVariantBase(b, n_sig_first_line, n_sig_last_line, params, rv, false), synchronized(synced) {
         if (signature.hasVarargs()) {
            flags |= QCF_USES_EXTRA_ARGS;
        }
    }

    DLLLOCAL ~UserMethodVariant() {
    }

    DLLLOCAL bool isMethodSynchronized() const override {
        return synchronized;
    }

    // the following defines the pure virtual functions that are common to all user variants
    COMMON_USER_VARIANT_FUNCTIONS

    DLLLOCAL virtual int parseInit(QoreFunction* f) override {
        source_qf = f;
        MethodFunctionBase* mf = static_cast<MethodFunctionBase*>(f);

        signature.resolve();
        // parseResolve and push current return type on stack; the variant is the code being parsed (qore#6843)
        ParseCodeInfoHelper rtih(mf->getName(), signature.getReturnTypeInfo(), this);

        // the implicit arguments of the body are those of its own call; a read of them outside any operator that sets
        // them is noted (qore#5805)
        ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

        int err = 0;

        // For AOT-compiled methods, statements is null (pre-compiled code)
        if (statements) {
            if (!mf->isStatic()) {
                if (!isAbstract()) {
                    err = statements->parseInitMethod(mf->MethodFunctionBase::getClass()->getTypeInfo(), this);
                }
            } else {
                err = statements->parseInit(this, mf->MethodFunctionBase::getClass());
            }
        }

        // recheck types against committed types if necessary
        if (recheck) {
            f->parseCheckDuplicateSignatureCommitted(&signature);
        }

        return err;
    }

    DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const override;

private:
    //! evaluates a synchronized method: holds the object's (or the class's) gate during the call
    /** Outlined from evalMethod(), so that the lock helper is not in the frame that every call of a method that is
        not synchronized puts on the stack (issue #5852)
    */
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalSynchronizedMethod(QoreObject* self, CodeEvaluationHelper& ceh,
            ExceptionSink* xsink) const;

    //! evaluates a method while code in the process is sandboxed: checks the sandboxed rule of non-public method
    //! calls first (qore#7102)
    /** Outlined from evalMethod(), so that its frame is as before the rule
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue evalCheckedMethod(QoreObject* self, CodeEvaluationHelper& ceh,
            ExceptionSink* xsink) const;
};

#define UMV(f) (reinterpret_cast<UserMethodVariant*>(f))
#define UMV_const(f) (reinterpret_cast<const UserMethodVariant*>(f))

class UserConstructorVariant : public ConstructorMethodVariant, public UserVariantBase {
protected:
    // base class argument list for constructors
    BCAList* bcal;

    //! the cached result of getDirectUserConstructor(): -1 if not computed yet, 1 if the variant is eligible, else 0
    mutable std::atomic<int8_t> direct_call{-1};

    DLLLOCAL virtual ~UserConstructorVariant();

public:
    DLLLOCAL UserConstructorVariant(ClassAccess n_access, StatementBlock* b, int n_sig_first_line, int n_sig_last_line,
            QoreValue params, BCAList* n_bcal, int64 n_flags = QCF_NO_FLAGS)
            : ConstructorMethodVariant(n_access, n_flags, true), UserVariantBase(b, n_sig_first_line, n_sig_last_line,
                params, nullptr, false), bcal(n_bcal) {
        if (signature.hasVarargs()) {
            flags |= QCF_USES_EXTRA_ARGS;
        }
    }

    // the following defines the pure virtual functions that are common to all user variants
    COMMON_USER_VARIANT_FUNCTIONS

    // final: the constructor prelude, inlined into the calls of the variant made through this class, calls it
    // without a virtual call (qore#8874: the cost of a construction)
    DLLLOCAL virtual const BCAList* getBaseClassArgumentList() const final {
        return bcal;
    }

    DLLLOCAL virtual bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
        BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    DLLLOCAL bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self,
            CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override {
        return evalConstructor({}, thisclass, self, ceh, bcl, bceal, xsink);
    }

    DLLLOCAL bool evalConstructor(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL bool evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    //! see ConstructorMethodVariant::getDirectUserConstructor()
    /** Only a variant that the fast call paths take (UserVariantBase::isStaticallyFastCallEligible(): not
        synchronized, no read of the implicit arguments, no declared functional domain, no type parameters, no default
        arguments, no parameter of a no-narrow container type), without QCF_NO_DOMAIN_THROW (which a debug build's
        CodeEvaluationHelper verifies); the arguments are checked by the caller (see
        ConstructorMethodFunction::evalConstructor())
    */
    DLLLOCAL const UserConstructorVariant* getDirectUserConstructor() const override;

    //! runs the constructor as evalConstructor() does, with the call set up by the caller (qore#7336)
    /** Makes what UserVariantExecHelper makes (the entry of the Program the call runs in, \a exec_pgm, or the
        variant's, the frame boundary, the parameters, which take the arguments, which need no conversion: see
        qore_eval_direct_user_constructor()) and what evalConstructorImpl() makes

        @param take_args true if \a args is a temporary list whose values the parameters take over, as
        UserVariantBase::setupCall() takes them over from a list it can edit
    */
    DLLLOCAL bool evalDirectConstructor(const QoreClass& thisclass, QoreObject* self, QoreListNode* args,
            bool take_args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, QoreProgram* exec_pgm,
            ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInit(QoreFunction* f) override;

    //! Set the BCAList for AOT deserialization (takes ownership)
    DLLLOCAL void setBCAList(BCAList* n_bcal);  // defined in QoreClass.cpp
};

//! Selected at parse time when a constructor declares a noncanonical base invocation.
class LexicalBaseConstructorVariant : public UserConstructorVariant {
public:
    using UserConstructorVariant::UserConstructorVariant;

    DLLLOCAL bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
            BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override {
        return evalLexicalConstructor(thisclass, self, ceh, bcl, bceal, xsink);
    }

    //! the base class constructors of the variant are invoked with its declaration's policy (evalConstructor()): it
    //! is called through CodeEvaluationHelper (qore#7336)
    DLLLOCAL const UserConstructorVariant* getDirectUserConstructor() const override {
        return nullptr;
    }
};

#define UCONV(f) (reinterpret_cast<UserConstructorVariant*>(f))
#define UCONV_const(f) (reinterpret_cast<const UserConstructorVariant*>(f))

//! The call of a destructor written in Qore that the release of an object makes
/** With uncontrolled APIs, a sandbox has a second budget for its cleanup (qore#9788), and the destructors of objects
    that exist when it is used up are not skipped.  The calls that are left then are shared by all of them, so the call
    of the destructor itself is not one of these: check_user_call() grants it once a time limit of the sandbox of its
    Program has ended and the end of its cleanup is certain, unless a memory limit is exceeded as well (see
    check_user_call_limits_pending()).
    What the destructor calls is counted as for any other code
*/
class QoreDestructorEntryHelper {
public:
    DLLLOCAL QoreDestructorEntryHelper();
    DLLLOCAL ~QoreDestructorEntryHelper();

    QoreDestructorEntryHelper(const QoreDestructorEntryHelper&) = delete;
    QoreDestructorEntryHelper& operator=(const QoreDestructorEntryHelper&) = delete;
};

//! The entry into the Program of its class that the call of a destructor makes
/** An entry into a sandboxed Program is refused when the sandbox's second budget for its cleanup is used up
    (qore#9788), but not that of a destructor: the objects that exist then are released as well.  Its loops and waits
    end at once
*/
class QoreDestructorProgramHelper {
public:
    //! @param pgm the Program of the class, or nullptr if the call enters none
    DLLLOCAL explicit QoreDestructorProgramHelper(const QoreProgram* pgm);
    DLLLOCAL ~QoreDestructorProgramHelper();

    QoreDestructorProgramHelper(const QoreDestructorProgramHelper&) = delete;
    QoreDestructorProgramHelper& operator=(const QoreDestructorProgramHelper&) = delete;

private:
    //! true if the thread has the mark of this call
    bool marked = false;
};

class UserDestructorVariant : public DestructorMethodVariant, public UserVariantBase {
protected:
public:
    DLLLOCAL UserDestructorVariant(StatementBlock* b, int n_sig_first_line, int n_sig_last_line)
            : DestructorMethodVariant(true), UserVariantBase(b, n_sig_first_line, n_sig_last_line, QoreValue(),
                nullptr, false) {
    }

    // the following defines the pure virtual functions that are common to all user variants
    COMMON_USER_VARIANT_FUNCTIONS

    DLLLOCAL virtual int parseInit(QoreFunction* f) override {
        source_qf = f;
        MethodFunctionBase* mf = static_cast<MethodFunctionBase*>(f);

        int err = signature.resolve();
        assert(!signature.getReturnTypeInfo() || signature.getReturnTypeInfo() == nothingTypeInfo);

        // push return type on stack (no return value can be used)
        ParseCodeInfoHelper rtih("destructor", nothingTypeInfo);

        // the implicit arguments of the body are those of its own call; a read of them outside any operator that sets
        // them is noted (qore#5805)
        ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

        // For AOT-compiled methods, statements is null (pre-compiled code)
        if (statements) {
            if (statements->parseInitMethod(mf->MethodFunctionBase::getClass()->getTypeInfo(), this) && !err) {
                err = -1;
            }
        }

        // only 1 variant is possible, no need to recheck types
        return err;
    }

    DLLLOCAL virtual void evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
            ExceptionSink* xsink) const override {
        // there cannot be any params
        assert(!signature.numParams());
        assert(!signature.getReturnTypeInfo() || signature.getReturnTypeInfo() == nothingTypeInfo);
        // an object that the code releases is deleted before the code goes on (qore#10306)
        RObject::DestructorCodeHelper dch;
        QoreDestructorEntryHelper entry;
        eval("destructor", 0, self, xsink, getClassPriv()).discard(xsink);
    }
};

#define UDESV(f) (reinterpret_cast<UserDestructorVariant*>(f))
#define UDESV_const(f) (reinterpret_cast<const UserDestructorVariant*>(f))

class UserCopyVariant : public CopyMethodVariant, public UserVariantBase {
protected:
    template <bool Lexical>
    DLLLOCAL bool evalCopyImpl(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
        CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const;
public:
   DLLLOCAL UserCopyVariant(ClassAccess n_access, StatementBlock* b, int n_sig_first_line, int n_sig_last_line, QoreValue params, RetTypeInfo* rv, bool synced) : CopyMethodVariant(n_access, true), UserVariantBase(b, n_sig_first_line, n_sig_last_line, params, rv, synced) {
   }

   // the following defines the pure virtual functions that are common to all user variants
   COMMON_USER_VARIANT_FUNCTIONS

   DLLLOCAL virtual int parseInit(QoreFunction* f) override;

   DLLLOCAL virtual bool evalCopy(const QoreClass &thisclass, QoreObject* self, QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const override;
};

//! A user copy's implicit base copies belong to its declaration, not to the external copy call site.
template <>
class LexicalUserVariant<UserCopyVariant> : public UserCopyVariant {
public:
    using UserCopyVariant::UserCopyVariant;
    QoreCallMatch matchCallArguments(const QoreCallMatchInput& input) const override {
        return qore_match_lexical_user_call(this, &signature, input);
    }
    CodeEvaluationHelper::PreparedCall prepareCallArguments(CodeEvaluationHelper& ceh,
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) const override {
        return ceh.prepareLexicalCallArguments(func, variant, const_cast<UserSignature*>(&signature),
            is_copy, cctx, self, runtime_resolved);
    }
    bool evalCopy(const QoreClass& thisclass, QoreObject* self, QoreObject* old, CodeEvaluationHelper& ceh,
            BCList* scl, ExceptionSink* xsink) const override {
        return evalCopyImpl<true>(thisclass, self, old, ceh, scl, xsink);
    }
};

#define UCOPYV(f) (reinterpret_cast<UserCopyVariant*>(f))

class BuiltinMethodVariant : public MethodVariant, public BuiltinFunctionVariantBase {
public:
    //! true for a method that must be given the caller's own lists and hashes: see QoreBuiltinArgs and
    //! qore_set_method_args_by_identity() (qore#9670)
    bool args_by_identity = false;

   DLLLOCAL BuiltinMethodVariant(ClassAccess n_access, bool n_final, int64 n_flags, int64 n_functionality,
        const QoreTypeInfo* n_returnTypeInfo, const type_vec_t &n_typeList = type_vec_t(),
        const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t(),
        bool n_const_method = false)
        : MethodVariant(n_access, n_final, n_flags, false, false, n_const_method),
            BuiltinFunctionVariantBase(n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names) {}

   // the following defines the pure virtual functions that are common to all builtin variants
   COMMON_BUILTIN_VARIANT_FUNCTIONS
};

//! Has each variant of a builtin method given the caller's own lists and hashes, not copies of those that weak
//! references designate (see QoreBuiltinArgs); called once when the class is made (qore#9670)
/** Only for a method that does not read their contents, or that reads them as QoreWeakReadGuard describes
*/
DLLLOCAL void qore_set_method_args_by_identity(const QoreMethod* m);

class BuiltinAbstractMethodVariant : public BuiltinMethodVariant {
public:
   DLLLOCAL BuiltinAbstractMethodVariant(ClassAccess n_access, int64 n_flags, const QoreTypeInfo* n_returnTypeInfo, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t(), bool n_const_method = false) : BuiltinMethodVariant(n_access, false, n_flags, QDOM_DEFAULT, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names, n_const_method) {
      abstract = true;
   }

   DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const override {
      assert(false);
      return QoreValue();
   }
};

class BuiltinNormalMethodVariantBase : public BuiltinMethodVariant {
public:
    DLLLOCAL BuiltinNormalMethodVariantBase(ClassAccess n_access, bool n_final, int64 n_flags, int64 n_functionality, const QoreTypeInfo* n_returnTypeInfo, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t(), bool n_const_method = false) : BuiltinMethodVariant(n_access, n_final, n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names, n_const_method) {}

    DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const;

    DLLLOCAL virtual QoreValue evalPseudoMethod(const QoreValue n, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const;

    //! the body of evalPseudoMethod() with the arguments and the runtime configuration that its frame gives
    DLLLOCAL QoreValue evalPseudoMethodIntern(const QoreValue n, const QoreListNode* args, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

private:
    //! the body of evalPseudoMethod() and evalPseudoMethodIntern(), inlined in both (QoreClass.cpp)
    /** @tparam Caller one value for each caller, so that each has a call wrapper of its own
        (qore_eval_builtin_call() with the lambda of its instance), which is inlined as it has one call
    */
    template <int Caller>
    DLLLOCAL QoreValue evalPseudoMethodBody(const QoreValue n, const QoreListNode* args, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

public:

    DLLLOCAL virtual QoreValue evalImpl(QoreObject* self, AbstractPrivateData* private_data, const QoreListNode* args,
        RuntimeConfig& rc, ExceptionSink* xsink) const = 0;
};

class BuiltinNormalMethodValueVariant : public BuiltinNormalMethodVariantBase {
protected:
    q_method_t method;

public:
    DLLLOCAL BuiltinNormalMethodValueVariant(q_method_t m, ClassAccess n_access, bool n_final = false, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const QoreTypeInfo* n_returnTypeInfo = 0, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t(), bool n_const_method = false) : BuiltinNormalMethodVariantBase(n_access, n_final, n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names, n_const_method), method(m) {
    }
    DLLLOCAL static BuiltinNormalMethodValueVariant* create(q_method_t method, ClassAccess access,
        bool final, int64 flags, int64 functionality, const QoreTypeInfo* return_type, const type_vec_t& types,
        const arg_vec_t& defaults, const name_vec_t& names, bool const_method = false);

    DLLLOCAL virtual QoreValue evalImpl(QoreObject* self, AbstractPrivateData* private_data, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) const {
        return method(self, private_data, args, rc, xsink);
    }
};

//! Registration selects alternate bodies only for native methods that forward a call.
class LexicalForwardingMethodVariant : public BuiltinNormalMethodValueVariant {
public:
    template <typename... Args>
    DLLLOCAL LexicalForwardingMethodVariant(q_method_t lexical_method, Args&&... args)
            : BuiltinNormalMethodValueVariant(std::forward<Args>(args)...), lexical_method(lexical_method) {
    }

    DLLLOCAL QoreValue evalLexicalMethod(QoreObject* self, CodeEvaluationHelper& ceh,
        ExceptionSink* xsink) const override;

private:
    const q_method_t lexical_method;
};

class BuiltinExternalNormalMethodValueVariant : public BuiltinNormalMethodVariantBase {
protected:
    q_external_method_t method;
    const void* ptr;

public:
    DLLLOCAL BuiltinExternalNormalMethodValueVariant(const void* n_ptr, q_external_method_t m, ClassAccess n_access, bool n_final = false, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const QoreTypeInfo* n_returnTypeInfo = 0, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t(), bool n_const_method = false) : BuiltinNormalMethodVariantBase(n_access, n_final, n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names, n_const_method), method(m), ptr(n_ptr) {
    }

    //! calls the check of the class for a variant with QCF_CONDITIONAL_ACCESS (qore#8285)
    DLLLOCAL bool isCallableNow(const QoreObject* self) const override;
    DLLLOCAL virtual QoreValue evalImpl(QoreObject* self, AbstractPrivateData* private_data, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) const override {
        return method(*qmethod, ptr, self, private_data, args, rc, xsink);
    }
};

class BuiltinStaticMethodValueVariant : public BuiltinMethodVariant {
protected:
    q_func_t static_method;

public:
    DLLLOCAL BuiltinStaticMethodValueVariant(q_func_t m, ClassAccess n_access, bool n_final = false, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const QoreTypeInfo* n_returnTypeInfo = 0, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) : BuiltinMethodVariant(n_access, n_final, n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names), static_method(m) {
    }

    DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh, ExceptionSink* xsink) const {
        CodeContextHelper cch(xsink, CT_BUILTIN, qmethod->getName(), 0, getClassPriv());

        return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
            QoreBuiltinArgs args(ceh.getArgs(), xsink, args_by_identity);
            if (*xsink) {
                return QoreValue();
            }
            return static_method(*args, ceh.getRuntimeConfig(), xsink);
        });
    }
};

class BuiltinExternalStaticMethodValueVariant : public BuiltinMethodVariant {
protected:
    q_external_static_method_t static_method;
    const void* ptr;

public:
    DLLLOCAL BuiltinExternalStaticMethodValueVariant(const void* n_ptr, q_external_static_method_t m, ClassAccess n_access, bool n_final = false, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const QoreTypeInfo* n_returnTypeInfo = 0, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) : BuiltinMethodVariant(n_access, n_final, n_flags, n_functionality, n_returnTypeInfo, n_typeList, n_defaultArgList, n_names), static_method(m), ptr(n_ptr) {
    }

    //! calls the check of the class for a variant with QCF_CONDITIONAL_ACCESS (qore#8285)
    DLLLOCAL bool isCallableNow(const QoreObject* self) const override;

    DLLLOCAL virtual QoreValue evalMethod(QoreObject* self, CodeEvaluationHelper& ceh,
            ExceptionSink* xsink) const override {
        CodeContextHelper cch(xsink, CT_BUILTIN, qmethod->getName(), 0, getClassPriv());

        return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
            QoreBuiltinArgs args(ceh.getArgs(), xsink);
            if (*xsink) {
                return QoreValue();
            }
            return static_method(*qmethod, ptr, *args, ceh.getRuntimeConfig(), xsink);
        });
    }
};

class BuiltinConstructorVariantBase : public ConstructorMethodVariant, public BuiltinFunctionVariantBase {
public:
    // return type info is set to 0 because the new operator actually returns the new object, not the constructor
    DLLLOCAL BuiltinConstructorVariantBase(ClassAccess n_access, int64 n_flags = QCF_USES_EXTRA_ARGS,
            int64 n_functionality = QDOM_DEFAULT, const type_vec_t &n_typeList = type_vec_t(),
            const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t())
            : ConstructorMethodVariant(n_access, n_flags),
            BuiltinFunctionVariantBase(n_flags, n_functionality, 0, n_typeList, n_defaultArgList, n_names) {
    }

    // the following defines the pure virtual functions that are common to all builtin variants
    COMMON_BUILTIN_VARIANT_FUNCTIONS

    // final: the constructor prelude, inlined into the calls of the variant made through this class, calls it
    // without a virtual call (qore#8874: the cost of a construction)
    DLLLOCAL virtual const BCAList* getBaseClassArgumentList() const final {
        return nullptr;
    }
};

class BuiltinConstructorValueVariant : public BuiltinConstructorVariantBase {
protected:
    q_constructor_t constructor;

public:
    DLLLOCAL BuiltinConstructorValueVariant(q_constructor_t m, ClassAccess n_access, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) : BuiltinConstructorVariantBase(n_access, n_flags, n_functionality, n_typeList, n_defaultArgList, n_names), constructor(m) {
    }

    DLLLOCAL virtual bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    DLLLOCAL bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self,
            CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override {
        return evalConstructor({}, thisclass, self, ceh, bcl, bceal, xsink);
    }

    DLLLOCAL bool evalConstructor(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL bool evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    //! see ConstructorMethodVariant::getDirectBuiltinConstructor()
    /** Only a variant without parameters (so no argument conversion and no default argument), with no flag that
        the variant search tests at run time (QCF_NOOP, QCF_RUNTIME_NOOP), without QCF_NO_DOMAIN_THROW (which a debug
        build's CodeEvaluationHelper verifies), without QCF_USES_EXTRA_ARGS (a variant that reads extra arguments
        gets an argument list from CodeEvaluationHelper, qore#9594), without the domains that the call decides
        (QORE_CALL_DECIDED_DOMAINS, which CodeEvaluationHelper checks against the sandbox and the borrower of a lent
        call, qore#8782), and public (so the access check of the variant search cannot refuse it); the functional
        domains are checked by the caller (see ConstructorMethodFunction::evalConstructor())
    */
    DLLLOCAL const BuiltinConstructorValueVariant* getDirectBuiltinConstructor() const override;

    //! runs the constructor as evalConstructor() does, with the call frame set up by the caller (qore#7336)
    DLLLOCAL bool evalDirectConstructor(const QoreClass& thisclass, QoreObject* self, BCList* bcl,
            BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

protected:
    //! runs the constructor of a class that runs the constructors of its base classes itself (qore#8874)
    /** For BuiltinConstructorRunningBaseClassesValueVariant, the variant of such a class

        @return true if the construction succeeded
    */
    DLLLOCAL bool evalConstructorRunningBaseClassConstructors(const QoreClass& thisclass, QoreObject* self,
            const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, bool lexical,
            ExceptionSink* xsink) const;
};

//! the variant of a builtin constructor of a class that runs the constructors of its base classes itself (qore#8874)
/** QoreClass::addConstructor() makes it in place of BuiltinConstructorValueVariant for a class with the flag
    (QoreClass::setConstructorRunsBaseClassConstructors(), which is refused once the class has a constructor), so that
    the constructors of other classes test no flag: every call runs evalConstructorRunningBaseClassConstructors(), and
    none is made without a CodeEvaluationHelper (getDirectBuiltinConstructor() returns nullptr)
*/
class BuiltinConstructorRunningBaseClassesValueVariant : public BuiltinConstructorValueVariant {
public:
    using BuiltinConstructorValueVariant::BuiltinConstructorValueVariant;

    DLLLOCAL bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
            BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    DLLLOCAL bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
            BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    //! the constructor of the class runs the constructors of its base classes: never called directly
    DLLLOCAL const BuiltinConstructorValueVariant* getDirectBuiltinConstructor() const override {
        return nullptr;
    }
};

class BuiltinExternalConstructorValueVariant : public BuiltinConstructorVariantBase {
protected:
    q_external_constructor_t constructor;
    const void* ptr;

public:
    DLLLOCAL BuiltinExternalConstructorValueVariant(const void* n_ptr, q_external_constructor_t m, ClassAccess n_access, int64 n_flags = QCF_USES_EXTRA_ARGS, int64 n_functionality = QDOM_DEFAULT, const type_vec_t &n_typeList = type_vec_t(), const arg_vec_t &n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) : BuiltinConstructorVariantBase(n_access, n_flags, n_functionality, n_typeList, n_defaultArgList, n_names), constructor(m), ptr(n_ptr) {
    }

    //! calls the check of the class for a variant with QCF_CONDITIONAL_ACCESS (qore#8285)
    DLLLOCAL bool isCallableNow(const QoreObject* self) const override;

    DLLLOCAL virtual bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    DLLLOCAL bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self,
            CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override {
        return evalConstructor({}, thisclass, self, ceh, bcl, bceal, xsink);
    }

    DLLLOCAL bool evalConstructor(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL bool evalConstructorImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh, BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const;

protected:
    //! see BuiltinConstructorValueVariant::evalConstructorRunningBaseClassConstructors() (qore#8874)
    DLLLOCAL bool evalConstructorRunningBaseClassConstructors(const QoreClass& thisclass, QoreObject* self,
            const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc, bool lexical,
            ExceptionSink* xsink) const;
};

//! see BuiltinConstructorRunningBaseClassesValueVariant (qore#8874)
class BuiltinExternalConstructorRunningBaseClassesValueVariant : public BuiltinExternalConstructorValueVariant {
public:
    using BuiltinExternalConstructorValueVariant::BuiltinExternalConstructorValueVariant;

    DLLLOCAL bool evalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
            BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;

    DLLLOCAL bool evalLexicalConstructor(const QoreClass& thisclass, QoreObject* self, CodeEvaluationHelper& ceh,
            BCList* bcl, BCEAList* bceal, ExceptionSink* xsink) const override;
};

class BuiltinDestructorVariantBase : public DestructorMethodVariant, public BuiltinFunctionVariantBase {
public:
    // the following defines the pure virtual functions that are common to all builtin variants
    COMMON_BUILTIN_VARIANT_FUNCTIONS
};

class BuiltinDestructorVariant : public BuiltinDestructorVariantBase {
protected:
    q_destructor_t destructor;

public:
    DLLLOCAL BuiltinDestructorVariant(q_destructor_t n_destructor) : destructor(n_destructor) {
    }

    DLLLOCAL virtual void evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
            ExceptionSink* xsink) const;
};

class BuiltinExternalDestructorVariant : public BuiltinDestructorVariantBase {
protected:
    q_external_destructor_t destructor;
    const void* ptr;

public:
    DLLLOCAL BuiltinExternalDestructorVariant(const void* ptr, q_external_destructor_t destructor) : destructor(destructor), ptr(ptr) {
    }

    DLLLOCAL virtual void evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
            ExceptionSink* xsink) const;
};

class BuiltinCopyVariantBase : public CopyMethodVariant, public BuiltinFunctionVariantBase {
protected:
public:
    DLLLOCAL BuiltinCopyVariantBase(const QoreClass* c)
        : CopyMethodVariant(Public),
        BuiltinFunctionVariantBase(0, QDOM_DEFAULT, c->getTypeInfo()) {
    }

    // the following defines the pure virtual functions that are common to all builtin variants
    COMMON_BUILTIN_VARIANT_FUNCTIONS

    DLLLOCAL bool evalCopy(const QoreClass& thisclass, QoreObject* self, QoreObject* old,
            CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const override;
    DLLLOCAL bool evalLexicalCopy(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
            QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const override;
    template <bool Lexical>
    DLLLOCAL bool evalCopyImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
            QoreObject* old, CodeEvaluationHelper& ceh, BCList* scl, ExceptionSink* xsink) const;
    DLLLOCAL virtual void evalImpl(const QoreClass &thisclass, QoreObject* self, QoreObject* old,
            AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) const = 0;
};

class BuiltinCopyVariant : public BuiltinCopyVariantBase {
protected:
    q_copy_t copy;

public:
    DLLLOCAL BuiltinCopyVariant(QoreClass* c, q_copy_t m) : BuiltinCopyVariantBase(c), copy(m) {
    }
    DLLLOCAL virtual void evalImpl(const QoreClass &thisclass, QoreObject* self, QoreObject* old,
            AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) const {
        copy(self, old, private_data, rc, xsink);
    }
};

class BuiltinExternalCopyVariant : public BuiltinCopyVariantBase {
protected:
    q_external_copy_t copy;
    const void* ptr;

public:
    DLLLOCAL BuiltinExternalCopyVariant(const void* n_ptr, QoreClass* c, q_external_copy_t m)
            : BuiltinCopyVariantBase(c), copy(m), ptr(n_ptr) {
    }

    DLLLOCAL virtual void evalImpl(const QoreClass &thisclass, QoreObject* self, QoreObject* old,
            AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) const {
        copy(thisclass, ptr, self, old, private_data, rc, xsink);
    }
};

// abstract class for method functions (static and non-static)
class NormalMethodFunction : public MethodFunctionBase {
public:
    DLLLOCAL NormalMethodFunction(const char* nme, const QoreClass* n_qc) : MethodFunctionBase(nme, n_qc, false) {
    }

    DLLLOCAL NormalMethodFunction(const NormalMethodFunction &old, const QoreClass* n_qc)
            : MethodFunctionBase(old, n_qc) {
    }

    DLLLOCAL virtual ~NormalMethodFunction() {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Normal;
    }

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    DLLLOCAL QoreValue evalMethod(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const;

    DLLLOCAL QoreValue evalMethod(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const;

    //! as evalMethod(), with a temporary argument list that the caller owns, whose values the parameters take over,
    //! as the AST interpreter's call moves its evaluated arguments into the parameters (issue #5882)
    DLLLOCAL QoreValue evalMethodGivenArgs(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx, QoreProgram* pgm_ctx) const;

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    // resolved_variant, if given, is set to the variant called if it can be reused for another call with arguments of
    // the same types, otherwise to nullptr (a variant selected by checking the elements of an argument)
    DLLLOCAL QoreValue evalMethodTmpArgs(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    DLLLOCAL QoreValue evalMethodTmpArgs(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodTmpArgsImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    DLLLOCAL QoreValue evalPseudoMethod(ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx = runtime_get_class()) const;

    DLLLOCAL QoreValue evalPseudoMethod(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx = runtime_get_class()) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalPseudoMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
        const qore_class_private* cctx = runtime_get_class()) const;

    //! evaluates a named call whose variant is resolved at run time by parameter name; the arguments are in source
    //! order with the names in "arg_names" (see QoreFunction::runtimeFindVariant()) and are evaluated by the call
    DLLLOCAL QoreValue evalMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
            const QoreListNode* args, const qore_class_private* cctx,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy = {}, QoreProgram* pgm_ctx = nullptr) const;

    //! evalMethodNamed() with temporary (evaluated) arguments, which the caller keeps
    DLLLOCAL QoreValue evalMethodTmpArgsNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
            QoreListNode* args, const qore_class_private* cctx,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy = {}, QoreProgram* pgm_ctx = nullptr) const;

    //! evaluates a named call of a pseudo-method resolved at run time by parameter name; the arguments are evaluated
    //! by the call (tmp_args false) or temporary values that the caller keeps
    DLLLOCAL QoreValue evalPseudoMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, const QoreValue n,
            const QoreListNode* args, bool tmp_args, const qore_class_private* cctx,
            const name_vec_t& arg_names,
            LexicalSemanticPolicy policy = {}) const;

    //! marks the method of a builtin pseudo-class for the calls without arguments that need no CodeEvaluationHelper
    /** Called once for each method of the builtin pseudo-classes when they are set up (pseudo_classes_init()), after
        their ancestries are final: the classes, their methods and their variants do not change afterwards.  Returns
        true if the method was marked (see QorePseudoNoArgsCalls.cpp, qore#7936).
    */
    DLLLOCAL bool initPseudoNoArgsCall();

    //! the variant that a call of the pseudo-method without arguments selects, if it can be made without
    //! CodeEvaluationHelper (see initPseudoNoArgsCall()), otherwise nullptr
    DLLLOCAL const BuiltinNormalMethodVariantBase* getPseudoNoArgsVariant() const {
        return pseudo_no_args_variant;
    }

    //! makes a call of the pseudo-method without arguments with its getPseudoNoArgsVariant()
    /** @param native_flags the native semantic policy of a lexical call, or 0
    */
    DLLLOCAL QoreValue evalPseudoMethodNoArgs(RuntimeConfig& rc, const QoreValue n, q_rt_flags_t native_flags,
            ExceptionSink* xsink) const;

private:
    //! see getPseudoNoArgsVariant()
    const BuiltinNormalMethodVariantBase* pseudo_no_args_variant = nullptr;
    //! the name of the frame of a call made by evalPseudoMethodNoArgs(), as CodeEvaluationHelper names it (ex:
    //! "<string>::size")
    std::string pseudo_no_args_call_name;
};

#define NMETHF(f) (reinterpret_cast<NormalMethodFunction*>(f))

// abstract class for method functions (static and non-static)
class StaticMethodFunction : public MethodFunctionBase {
public:
    DLLLOCAL StaticMethodFunction(const char* nme, const QoreClass* n_qc) : MethodFunctionBase(nme, n_qc, true) {
    }
    DLLLOCAL StaticMethodFunction(const StaticMethodFunction &old, const QoreClass* n_qc)
            : MethodFunctionBase(old, n_qc) {
    }
    DLLLOCAL virtual ~StaticMethodFunction() {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Static;
    }

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    /** @param check_self the object that the method is called through (o.s()), which is checked after the arguments:
        arguments that deleted it raise the error of a method call on a deleted object (issue #6056); nullptr for a
        call without an object (or through self in a method: s())
    */
    DLLLOCAL QoreValue evalMethod(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreObject* check_self = nullptr) const;

    DLLLOCAL QoreValue evalMethod(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreObject* check_self = nullptr) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreObject* check_self = nullptr) const;

    //! as evalMethod(), with a temporary argument list that the caller owns, whose values the parameters take over,
    //! as the AST interpreter's call moves its evaluated arguments into the parameters (issue #5882)
    DLLLOCAL QoreValue evalMethodGivenArgs(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreListNode* args,
            const qore_class_private* cctx, QoreProgram* pgm_ctx, const QoreTypeInfo* receiver_type_info) const;

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    // resolved_variant, if given, is set to the variant called if it can be reused for another call with arguments of
    // the same types, otherwise to nullptr (a variant selected by checking the elements of an argument)
    DLLLOCAL QoreValue evalMethodTmpArgs(ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreListNode* args,
            const qore_class_private* cctx = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    DLLLOCAL QoreValue evalMethodTmpArgs(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreListNode* args,
            const qore_class_private* cctx = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodTmpArgsImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, QoreListNode* args,
            const qore_class_private* cctx = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const;

    //! evaluates a named call whose variant is resolved at run time by parameter name; the arguments are in source
    //! order with the names in "arg_names" (see QoreFunction::runtimeFindVariant()) and are evaluated by the call
    /** @param check_self the object that the method is called through, checked after the arguments (see
        evalMethod())
    */
    DLLLOCAL QoreValue evalMethodNamed(ExceptionSink* xsink, RuntimeConfig& rc, const QoreListNode* args,
            const qore_class_private* cctx, const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy = {}, QoreProgram* pgm_ctx = nullptr, QoreObject* check_self = nullptr) const;

    //! evalMethodNamed() with temporary (evaluated) arguments, which the caller keeps
    DLLLOCAL QoreValue evalMethodTmpArgsNamed(ExceptionSink* xsink, RuntimeConfig& rc, QoreListNode* args,
            const qore_class_private* cctx, const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t& arg_names,
            LexicalSemanticPolicy policy = {}, QoreProgram* pgm_ctx = nullptr, QoreObject* check_self = nullptr) const;
};

#define SMETHF(f) (reinterpret_cast<StaticMethodFunction*>(f))

// abstract class for constructor method functions
class ConstructorMethodFunction : public MethodFunctionBase {
public:
    DLLLOCAL ConstructorMethodFunction(const QoreClass* n_qc) : MethodFunctionBase("constructor", n_qc, false) {
    }
    DLLLOCAL ConstructorMethodFunction(const ConstructorMethodFunction &old, const QoreClass* n_qc)
            : MethodFunctionBase(old, n_qc) {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Constructor;
    }

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    //! @param tmp_args true if \a args is a temporary list with one reference, whose values the call takes over
    //! (see CodeEvaluationHelper), instead of copying the list to convert an argument
    DLLLOCAL bool evalConstructor(const AbstractQoreFunctionVariant* variant, const QoreClass &thisclass,
            QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink, bool tmp_args = false) const;

    DLLLOCAL bool evalConstructor(LexicalSemanticPolicy policy, const AbstractQoreFunctionVariant* variant, const QoreClass &thisclass,
            QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink, bool tmp_args = false) const;

    template <bool Lexical>
    DLLLOCAL bool evalConstructorImpl(LexicalSemanticPolicy policy, const AbstractQoreFunctionVariant* variant, const QoreClass &thisclass,
            QoreObject* self, const QoreListNode* args, BCList* bcl, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink, bool tmp_args = false) const;

    DLLLOCAL MethodFunctionBase* copy(const QoreClass* n_qc) const override {
        return new ConstructorMethodFunction(*this, n_qc);
    }
};

#define CONMF(f) (reinterpret_cast<ConstructorMethodFunction*>(f))

#ifdef DEBUG
//! Makes the next call of the builtin destructor of the class with the given name in the thread fail with an exception
//! before it is entered; an empty name disarms it
DLLLOCAL void qore_dbg_refuse_destructor(const char* cname);
#endif

// abstract class for destructor method functions
class DestructorMethodFunction : public MethodFunctionBase {
public:
    DLLLOCAL DestructorMethodFunction(const QoreClass* n_qc) : MethodFunctionBase("destructor", n_qc, false) {
    }
    DLLLOCAL DestructorMethodFunction(const DestructorMethodFunction &old, const QoreClass* n_qc)
            : MethodFunctionBase(old, n_qc) {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Destructor;
    }
    DLLLOCAL void evalDestructor(const QoreClass &thisclass, QoreObject* self, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    DLLLOCAL MethodFunctionBase* copy(const QoreClass* n_qc) const override {
        return new DestructorMethodFunction(*this, n_qc);
    }
};

#define DESMF(f) (reinterpret_cast<DestructorMethodFunction*>(f))

// abstract class for copy method functions
class CopyMethodFunction : public MethodFunctionBase {
public:
    DLLLOCAL CopyMethodFunction(const QoreClass* n_qc) : MethodFunctionBase("copy", n_qc, false) {
    }
    DLLLOCAL CopyMethodFunction(const CopyMethodFunction &old, const QoreClass* n_qc)
            : MethodFunctionBase(old, n_qc) {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Copy;
    }
    DLLLOCAL bool evalCopy(const QoreClass &thisclass, QoreObject* self, QoreObject* old, BCList* scl,
            RuntimeConfig& rc, ExceptionSink* xsink) const;
    DLLLOCAL bool evalCopy(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        QoreObject* old, BCList* scl, RuntimeConfig& rc, ExceptionSink* xsink) const;
    template <bool Lexical>
    DLLLOCAL bool evalCopyImpl(LexicalSemanticPolicy policy, const QoreClass& thisclass, QoreObject* self,
        QoreObject* old, BCList* scl, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL MethodFunctionBase* copy(const QoreClass* n_qc) const override {
        return new CopyMethodFunction(*this, n_qc);
    }
};

#define COPYMF(f) (reinterpret_cast<CopyMethodFunction*>(f))

class BuiltinSystemConstructorBase : public MethodFunctionBase {
public:
    DLLLOCAL BuiltinSystemConstructorBase(const QoreClass* n_qc) : MethodFunctionBase("constructor", n_qc, false) {
    }
    DLLLOCAL BuiltinSystemConstructorBase(const BuiltinSystemConstructorBase &old, const QoreClass* n_qc) : MethodFunctionBase(old, n_qc) {
    }

    DLLLOCAL method_type_e getMethodType() const override {
        return MT_Constructor;
    }
    DLLLOCAL virtual void eval(const QoreClass &thisclass, QoreObject* self, int code, va_list args) const = 0;

    DLLLOCAL MethodFunctionBase* copy(const QoreClass* n_qc) const override = 0;
};

#define BSYSCONB(f) (reinterpret_cast<BuiltinSystemConstructorBase* >(f))

// system constructors are not accessed from userspace so we don't need to conform
// to the abstract class structure
class BuiltinSystemConstructor : public BuiltinSystemConstructorBase {
protected:
    q_system_constructor_t system_constructor;

public:
    DLLLOCAL BuiltinSystemConstructor(const QoreClass* n_qc, q_system_constructor_t m) : BuiltinSystemConstructorBase(n_qc), system_constructor(m) {
    }

    DLLLOCAL BuiltinSystemConstructor(const BuiltinSystemConstructor &old, const QoreClass* n_qc) : BuiltinSystemConstructorBase(old, n_qc), system_constructor(old.system_constructor) {
    }

    DLLLOCAL virtual void eval(const QoreClass &thisclass, QoreObject* self, int code, va_list args) const {
        system_constructor(self, code, args);
    }

    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const {
        return new BuiltinSystemConstructor(*this, n_qc);
    }
};

class BuiltinNormalMethod : public NormalMethodFunction {
public:
    DLLLOCAL BuiltinNormalMethod(const QoreClass* n_qc, const char* mname) : NormalMethodFunction(mname, n_qc) {
    }

    DLLLOCAL BuiltinNormalMethod(const BuiltinNormalMethod &old, const QoreClass* n_qc) : NormalMethodFunction(old, n_qc) {
    }

    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const {
        return new BuiltinNormalMethod(*this, n_qc);
    }
};

class BuiltinStaticMethod : public StaticMethodFunction {
public:
    DLLLOCAL BuiltinStaticMethod(const QoreClass* n_qc, const char* mname) : StaticMethodFunction(mname, n_qc) {
    }

    DLLLOCAL BuiltinStaticMethod(const BuiltinStaticMethod &old, const QoreClass* n_qc) : StaticMethodFunction(old, n_qc) {
    }

    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const {
        return new BuiltinStaticMethod(*this, n_qc);
    }
};

class NormalUserMethod : public NormalMethodFunction {
public:
    DLLLOCAL NormalUserMethod(const QoreClass* n_qc, const char* mname) : NormalMethodFunction(mname, n_qc) {
    }
    DLLLOCAL NormalUserMethod(const NormalUserMethod &old, const QoreClass* n_qc) : NormalMethodFunction(old, n_qc) {
    }
    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const {
        return new NormalUserMethod(*this, n_qc);
    }
};

class StaticUserMethod : public StaticMethodFunction {
public:
    DLLLOCAL StaticUserMethod(const QoreClass* n_qc, const char* mname) : StaticMethodFunction(mname, n_qc) {
    }
    DLLLOCAL StaticUserMethod(const StaticUserMethod &old, const QoreClass* n_qc) : StaticMethodFunction(old, n_qc) {
    }
    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const {
        return new StaticUserMethod(*this, n_qc);
    }
};

class QoreMemberInfoBase {
protected:
    const QoreTypeInfo* typeInfo;
    // Default initializers alias typeInfo. Only legacy code owns a separate conversion descriptor.
    const QoreTypeInfo* initializer_type_info;
    std::shared_ptr<const QoreTypeInfo> initializer_filter;
    LexicalSemanticPolicy initializer_policy;
    //! the class that declares the member: the first class where it is accessible (or the class it was copied to);
    //! set for a normal member (QoreMemberInfo) only
    const qore_class_private* decl_cls = nullptr;
    bool instance_initializer = false;
    //! true if the initialization expression needs an object (see QoreParseObjectUseRecorder, qore#8987)
    bool init_needs_object = false;
    //! true if declared with raw constructor-call syntax (Cls m(...))
    bool raw_construct_decl = false;

public:
    //! the base declarations of the mortal derived types of the initializer expression, which the declaration names,
    //! as the expression can run after its Program is deleted (issue #6419)
    std::vector<QoreTypeOwner*> init_base_owners;

protected:
    DLLLOCAL QoreMemberInfoBase(const QoreMemberInfoBase& old, bool copy_initializer = true) : typeInfo(old.typeInfo),
            initializer_type_info(old.initializer_type_info), initializer_filter(old.initializer_filter),
            initializer_policy(old.initializer_policy), decl_cls(old.decl_cls),
            instance_initializer(old.instance_initializer),
            init_needs_object(copy_initializer && old.init_needs_object),
            raw_construct_decl(old.raw_construct_decl),
            init_base_owners(copy_initializer ? old.init_base_owners : std::vector<QoreTypeOwner*>()),
            loc(old.loc), parseTypeInfo(copy_initializer && old.parseTypeInfo
                ? new QoreParseTypeInfo(*old.parseTypeInfo) : nullptr),
            decl_pwo(old.decl_pwo), has_decl_po(old.has_decl_po) {
        // referenced last, as the destructor does not run if the constructor throws (qore#9292)
        if (copy_initializer) {
            exp = old.exp.refSelf();
        }
    }

public:
    //! records the parse options and warnings of the code that declares the member, which its initializer is
    //! initialized and runs with
    DLLLOCAL void bindDeclarationParseOptions(const ParseWarnOptions& pwo) {
        decl_pwo = pwo;
        has_decl_po = true;
    }

    DLLLOCAL void setRawConstructDecl() {
        raw_construct_decl = true;
    }

    //! the parse options and warnings of the code that declares the member, which its initializer is initialized and
    //! runs with
    /** Set by the parser (bindDeclarationParseOptions()) for a member or static variable declared in Qore source; a
        member without a Qore initializer (builtin, or of a compiled class) has none; see the parseInit() methods,
        QoreVarInfo::evalInit() and qore_class_private::initMember() (qore#6273, qore#6292)
    */
    ParseWarnOptions decl_pwo;
    //! true if \a decl_pwo is set
    bool has_decl_po = false;

protected:

public:
    // initialization expression
    QoreValue exp{};

    // store parse location in case of errors
    const QoreProgramLocation* loc;
    QoreParseTypeInfo* parseTypeInfo;

    //! returns the class that declares a normal member (QoreMemberInfo), or nullptr for another kind of member
    DLLLOCAL const qore_class_private* getDeclaringClass() const {
        return decl_cls;
    }

    //! returns true if the initialization expression needs an object: it refers to self, a member or a method of the
    //! object, or starts a background expression in its context (see QoreParseObjectUseRecorder, qore#8987)
    /** Only the initialization expression of a normal member can need an object; it is evaluated without one only
        by QoreExternalMemberBase::getDefaultValue(), which refuses an expression that needs one
    */
    DLLLOCAL bool initNeedsObject() const {
        return init_needs_object;
    }

    //! sets the flag that the initialization expression needs an object, for a member read from an AOT binary
    DLLLOCAL void setInitNeedsObject() {
        init_needs_object = true;
    }

    //! returns true if the initialization expression is code to evaluate (a value that needs no evaluation is not)
    /** The code is that of the Program that declared the member; see QoreDeclaringProgramHelper
    */
    DLLLOCAL bool initIsCode() const {
        if (!exp.isPointer()) {
            return false;
        }
        const AbstractQoreNode* n = exp.getPtr();
        return n && n->needs_eval();
    }

    DLLLOCAL QoreMemberInfoBase(const QoreProgramLocation* loc, const QoreTypeInfo* n_typeinfo = nullptr,
            QoreParseTypeInfo* n_parseTypeInfo = nullptr, QoreValue e = QoreValue())
            : typeInfo(n_typeinfo), initializer_type_info(n_typeinfo), exp(e), loc(loc), parseTypeInfo(n_parseTypeInfo) {
    }

    DLLLOCAL ~QoreMemberInfoBase() {
        del();
    }

    DLLLOCAL void del() {
        exp.discard(nullptr);
        if (parseTypeInfo) {
            delete parseTypeInfo;
            parseTypeInfo = nullptr;
        }
    }

    //! Source-only binding; module APIs and AOT construction keep the canonical initializer target.
    DLLLOCAL void bindInitializationPolicy(LexicalSemanticPolicy policy, bool instance_member = false) {
        initializer_policy = policy;
        instance_initializer = instance_member;
        refreshInitializationFilter();
    }

    //! Called during parsing or cold generic hashdecl specialization after resolving the declared type.
    DLLLOCAL void refreshInitializationFilter() {
        initializer_filter = qore_make_initializer_filter(typeInfo, initializer_policy, instance_initializer);
        initializer_type_info = initializer_filter ? initializer_filter.get() : typeInfo;
    }

    //! For object-free reflection, which cannot use the instance filter that reads the stack object
    DLLLOCAL LexicalSemanticPolicy getInitializerPolicy() const {
        return initializer_policy;
    }

    DLLLOCAL const QoreTypeInfo* getInitializerTypeInfo() const {
        return initializer_type_info;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    //! resolves the declared type, if it is not resolved yet, without initializing the initializer
    /** Called by qore_class_private::initializeIntern() before the class signature is made, which includes the
        resolved type (qore#7457); parseInit() resolves the type itself if this was not called

        @return 0 for OK, -1 if the type could not be resolved (a parse exception has been raised)
    */
    DLLLOCAL int parseResolveDeclaredType();

    DLLLOCAL const QoreTypeInfo* parseGetTypeInfo() const {
        // we cannot tell if the member has been initialized, so we return anyTypeInfo here for potential references
        return QoreTypeInfo::isReference(typeInfo) ? anyTypeInfo : typeInfo;
        //return typeInfo;
    }

    DLLLOCAL bool parseHasTypeInfo() const {
        return (typeInfo || parseTypeInfo);
    }
};

class QoreMemberInfoBaseAccess : public QoreMemberInfoBase {
public:
    ClassAccess access;

    DLLLOCAL QoreMemberInfoBaseAccess(const QoreProgramLocation* loc, const QoreTypeInfo* n_typeinfo = nullptr,
            QoreParseTypeInfo* n_parseTypeInfo = nullptr, QoreValue e = QoreValue(), ClassAccess n_access = Public) :
        QoreMemberInfoBase(loc, n_typeinfo, n_parseTypeInfo, e), access(n_access) {
    }

    DLLLOCAL ClassAccess getAccess() const {
        return access;
    }

    //! marks the member as already parse-initialized, so that parseInit() becomes a no-op
    /** used for members deserialized from an AOT binary: the type is already resolved and any
        initialization expression tree was reconstructed in its post-parse-init form by the AOT
        expression readers, which must not be parse-initialized a second time
    */
    DLLLOCAL void setParseInitDone() {
        assert(!init);
        assert(!parseTypeInfo);
        init = true;
    }

    //! returns true if the member has completed parse initialization
    DLLLOCAL bool isParseInitDone() const {
        return init;
    }

protected:
    DLLLOCAL QoreMemberInfoBaseAccess(const QoreMemberInfoBaseAccess& old, ClassAccess n_access,
            bool copy_initializer = true)
            : QoreMemberInfoBase(old, copy_initializer), access(old.access >= n_access ? old.access : n_access),
            init(old.init) {
    }

    bool init = false;
};

// a class in the list of the classes where a member is accessible after the first one (see QoreMemberInfo), the
// last one first; a member imported from a base class shares the list of the member it was copied from, so that
// the members of a class in a deep hierarchy do not each have a copy of the list, which has an entry for each level
// of the hierarchy (issue #6106)
struct QoreMemberClassNode {
    const qore_class_private* cls;
    std::shared_ptr<QoreMemberClassNode> next;

    DLLLOCAL QoreMemberClassNode(const qore_class_private* cls, std::shared_ptr<QoreMemberClassNode> next)
            : cls(cls), next(std::move(next)) {
    }

    // releases the rest of the list iteratively, as it is as long as the hierarchy is deep
    DLLLOCAL ~QoreMemberClassNode() {
        std::shared_ptr<QoreMemberClassNode> n = std::move(next);
        while (n && n.use_count() == 1) {
            n = std::move(n->next);
        }
    }
};

// maps from an accessing context to the object storage context
typedef std::map<const qore_class_private*, const qore_class_private*> cls_context_map_t;

// list of inherited member info data structures for initialization
typedef std::deque<const QoreMemberInfo*> member_info_list_t;

//! Refuses the builtin code of a class with functional domains that serves a member access (qore#8026)
/** The accessors of a declared member held in external storage (QoreClass::addBuiltinMemberWithAccessors()), the
    member write gate of a class (QoreClass::setMemberWriteGate()) and the accessors of a static variable
    (QoreClass::addBuiltinStaticVarWithAccessors()) are builtin code of the class that registered them, which a member
    access runs as a method call runs a builtin method of the class; the access is decided as such a call is, by the
    functional domains of that class (\a domain): against the effective parse options of the Program that a method
    call of the class enters (qore_get_method_pgm_context(), with the override of a call of module code for a module's
    Program entered from another one) and, for a Program entered from another one, the restrictions of the
    code that makes the access, as for such a call (qore#7543); else against the runtime parse options of that code;
    and against the restriction from external information of a host Program called for a borrower, and a sandbox
    that governs the code and refuses uncontrolled APIs (as check_sandbox_restricted_builtin() in Function.cpp
    decides for a method)

    @param domain the functional domains of the class; must not be QDOM_DEFAULT (the callers test it first, so that
    the accesses of the classes without domains cost a test)
    @param cls the class, for the error message
    @param member the name of the member, or nullptr for a static variable
    @param xsink for the INVALID-FUNCTION-ACCESS exception that a refused access raises

    @return 0 if the access may proceed, -1 if it is refused (an exception was raised)
*/
DLLLOCAL int qore_check_builtin_member_code_domain(int64 domain, const QoreClass& cls, const char* member,
        ExceptionSink* xsink);

//! the accessors of a declared member whose value is held in external storage owned by a module
/** shared by the declaring class's member and every copy inherited by a subclass; the module data is released when
    the last of them is destroyed

    @see QoreClass::addBuiltinMemberWithAccessors()
*/
class QoreMemberAccessors {
public:
    //! reads the value
    const q_member_get_t get;
    //! writes the value
    const q_member_set_t set;
    //! releases the module data
    const q_member_del_t del;
    //! the module data
    const void* const ptr;
    //! the ID of the class whose private data the accessors are given
    const qore_classid_t classid;

    DLLLOCAL QoreMemberAccessors(q_member_get_t get, q_member_set_t set, q_member_del_t del, const void* ptr,
            qore_classid_t classid) : get(get), set(set), del(del), ptr(ptr), classid(classid) {
        assert(get && set);
    }

    DLLLOCAL ~QoreMemberAccessors() {
        if (del) {
            del(ptr);
        }
    }

    QoreMemberAccessors(const QoreMemberAccessors&) = delete;
    QoreMemberAccessors& operator=(const QoreMemberAccessors&) = delete;
};

// the access stored here is a composite access for the member; the maximum of the class inheritance access
// (for accessible members imported from base classes) and the member's access in the class where it's
// defined
class QoreMemberInfo : public QoreMemberInfoBaseAccess {
    friend class qore_class_private;
public:
    DLLLOCAL QoreMemberInfo(const QoreProgramLocation* loc, const QoreTypeInfo* n_typeInfo = nullptr,
            QoreParseTypeInfo* n_parseTypeInfo = nullptr, QoreValue e = QoreValue(), ClassAccess n_access = Public,
            const qore_class_private* qc = nullptr)
            : QoreMemberInfoBaseAccess(loc, n_typeInfo, n_parseTypeInfo, e, n_access), is_local(true) {
        decl_cls = qc;
    }

    // copy to a new class - same member, new class
    DLLLOCAL QoreMemberInfo(const QoreMemberInfo& old, const qore_class_private* cls);

    QoreMemberInfo(const QoreMemberInfo&) = delete;
    QoreMemberInfo& operator=(const QoreMemberInfo&) = delete;

    DLLLOCAL ~QoreMemberInfo();

    DLLLOCAL void setDeclaringClass(const qore_class_private* qc) {
        assert(!decl_cls);
        decl_cls = qc;
        assert(is_local);
    }

    // returns true if the member is a locally-defined member with private:internal member access
    DLLLOCAL bool isLocalInternal() const {
        return is_local && access == Internal;
    }

    // returns true if the member is locally defined
    DLLLOCAL bool local() const {
        return is_local;
    }

    //! returns true if the class that declares the member declares it private or private:internal (qore#6843)
    /** The access of a member imported from a base class is the maximum of its declared access and the access of the
        inheritance; this is the declared access alone, which decides whether code of a class that sandboxed code
        declared can use the member (see qore_class_private::sandboxDeniesPrivateAccess())
    */
    DLLLOCAL bool declaredNonPublic() const {
        return is_local ? access > Public : decl_non_public;
    }

    // returns the class where the member was declared
    DLLLOCAL const qore_class_private* getClass() const {
        return decl_cls;
    }

    //! returns the number that gives the order in which the member was declared
    DLLLOCAL uint64_t getDeclSeq() const {
        return decl_seq;
    }

    // returns the last class where the member is accessible
    DLLLOCAL const qore_class_private* getLastClass() const {
        return cls_list ? cls_list->cls : decl_cls;
    }

    // issue #2970: returns the class ptr to be used to access the member data in the object; nullptr means to access in the standard object hash
    DLLLOCAL const qore_class_private* getClassContext(const qore_class_private* class_ctx) const {
        if (local() && class_ctx == getClass()) {
            if (access == Internal) {
                return class_ctx;
            }
            return nullptr;
        }
        if (cls_context_map) {
            cls_context_map_t::const_iterator i = cls_context_map->find(class_ctx);
            if (i != cls_context_map->end()) {
                return i->second;
            }
        }

        return nullptr;
    }

    DLLLOCAL size_t getContextSize() const {
        return cls_context_map ? cls_context_map->size() : 0;
    }

    //! drops the context entries and the parent declarations that the imports of the class added to a member that it
    //! declares, leaving its declaration (qore#7701)
    /** The members of a class are built again from these and the imports of the members of its parent classes (see
        qore_class_private::rebuildBuiltinMembers()), which add them again: context entries are mapped once, but the
        parent declarations of a member would be listed twice (and initialized twice)
    */
    DLLLOCAL void dropImportedContexts() {
        assert(is_local);
        delete cls_context_map;
        cls_context_map = nullptr;
        delete member_info_list;
        member_info_list = nullptr;
    }

    //! returns the type of the member that an access in a class context uses (issue #6670)
    /** @param mem the name of the member
        @param member_class_ctx the storage of the access, as returned by getClassContext()

        A member held in the storage of another class (\a member_class_ctx) is that class's own declaration, which
        this member hides in the object's class: its type is the type of that declaration, not of this one
    */
    DLLLOCAL const QoreTypeInfo* getStorageTypeInfo(const char* mem,
            const qore_class_private* member_class_ctx) const {
        if (member_class_ctx && member_class_ctx != getClass()) {
            return getStorageTypeInfoIntern(mem, member_class_ctx);
        }
        return getTypeInfo();
    }

    //! returns the type of the declaration of the member in \a storage_cls; see getStorageTypeInfo()
    DLLLOCAL const QoreTypeInfo* getStorageTypeInfoIntern(const char* mem,
            const qore_class_private* storage_cls) const;

    // issue #2970: marks the member to be accessed with the classes in the argument when
    // accessing the object's data
    DLLLOCAL void addContextAccess(const QoreMemberInfo& mi);

    // issue #2970: marks the member to be accessed with the classes in the argument when
    // accessing the object's data
    DLLLOCAL void addContextAccess(const QoreMemberInfo& mi, const qore_class_private* qc);

    // issue #6393: copies the context entries of the given member, which shares the storage of this member
    DLLLOCAL void addContextMap(const QoreMemberInfo& mi);

    //! merges the same declaration reached through another path of the hierarchy of the class (qore#6523)
    /** A member declared in a class that the hierarchy reaches through several paths is one member of the object
        with the least restrictive access of the paths: if it is accessible through one of them, its value is in the
        standard object data for every class context; otherwise it is in the storage of the first path, for the
        class contexts of every path

        @param mi the member as it is in the base class of the other path
        @param mi_access the access that the member has in this class through the other path; if this member is not
        accessible, neither is \a mi
    */
    DLLLOCAL void mergeDeclarationPath(const QoreMemberInfo& mi, ClassAccess mi_access);

    //! adds the class contexts that access this declaration of the member to \a ctx (qore#6523)
    DLLLOCAL void getDeclarationContexts(std::set<const qore_class_private*>& ctx) const;

    //! copies the context entries of the given member (qore#6523)
    /** The entries of a declaration that this member has already (reached through another path of the hierarchy) get
        the storage that this member gives it; the entries of this declaration are not copied if this member is
        accessible (its value is in the standard object data)
    */
    DLLLOCAL void mergeContextMap(const QoreMemberInfo& mi);

    //! removes the context entries of the class contexts of this declaration of an accessible member (qore#6523)
    DLLLOCAL void dropDeclarationContexts();

    DLLLOCAL void addContextAccessForClass(const qore_class_private* class_ctx,
            const qore_class_private* member_class_ctx);

    // issue #2970: returns the number of parent class members to initialize
    DLLLOCAL size_t numParentMembers() const {
        return member_info_list ? member_info_list->size() : 0;
    }

    // issue #2970: initialization begin
    DLLLOCAL member_info_list_t::const_iterator initializationBegin() const {
        assert(member_info_list);
        return member_info_list->begin();
    }

    // issue #2970: initialization end
    DLLLOCAL member_info_list_t::const_iterator initializationEnd() const {
        assert(member_info_list);
        return member_info_list->end();
    }

    // initializes the member
    DLLLOCAL int parseInit(const char* name, LocalVar& selfid);

    // sets the transient flag
    DLLLOCAL void setTransient() {
        assert(!is_transient);
        is_transient = true;
    }

    // returns the transient flag
    DLLLOCAL bool getTransient() const {
        return is_transient;
    }

    //! returns the accessors of a member whose value is held in external storage, or nullptr for a normal member
    DLLLOCAL const QoreMemberAccessors* getAccessors() const {
        return accessors.get();
    }

    //! sets the accessors of a member whose value is held in external storage
    DLLLOCAL void setAccessors(std::shared_ptr<const QoreMemberAccessors> a) {
        assert(!accessors);
        accessors = std::move(a);
    }

private:
    // the accessors of a member whose value is held in external storage owned by a module; shared with the copies of
    // the member in subclasses
    std::shared_ptr<const QoreMemberAccessors> accessors;
    // the other classes where this member is accessible, the last one first
    std::shared_ptr<QoreMemberClassNode> cls_list;
    // maps class contexts to class pointers in object storage for private members
    cls_context_map_t* cls_context_map = nullptr;
    // list of inherited members for initialization
    member_info_list_t* member_info_list = nullptr;
    // the order in which the member was declared: a class lists the members that it inherits before its own, so the
    // list does not give the order; a copy has the number of the member that it is a copy of (issue #7180)
    uint64_t decl_seq = qore_next_decl_seq();

    // During parseInit(), the declaration and copies waiting for its initializer form a circular list.
    // A member removed during inheritance resolution can unlink itself without extending its lifetime.
    mutable QoreMemberInfo* pending_init_next = nullptr;
    DLLLOCAL void deferInitializerCopy(const QoreMemberInfo& old);
    DLLLOCAL void finishInitializer(bool resolved);

    // local flag
    bool is_local,
        // transient flag
        is_transient = false,
        // the member is not public in the class that declares it, for a member imported from a base class (see
        // declaredNonPublic())
        decl_non_public = false;

    /**
        @param old the old object
        @param cls the new class inheriting the member
        @param cls_access the inheritance access modifier for qc relative to this class

        issue #2970:
        1) ensure that inherited members get marked with the correct access information: max of declared member access
            and class inheritance access
        2) mark members imported from "private:internal" class inheritance with the class context
    */
    DLLLOCAL QoreMemberInfo(const QoreMemberInfo& old, const qore_class_private* cls, ClassAccess cls_access);
};

#ifdef DEBUG
//! the test hook that the copy of a static variable calls with the read lock of the source variable held (qore#7843)
/** Called with the source variable; see qore_dbg_set_static_var_copy_hook()
*/
DLLLOCAL extern std::atomic<void (*)(const void*)> qore_static_var_copy_hook;

//! the test hook that the first-run initialization of a static variable calls (qore#7876)
/** Called with the variable and the phase: 0 after the initializer is evaluated, before its value is stored, with no
    lock of the variable held; 1 while the value is stored, with the write lock of the variable held; 2 when a first
    access is about to wait for the initializer that another thread runs, once it failed to enter the initialization
    gate without blocking (qore#7880, qore#8138); 3 when the initializer starts,
    with the variable's initialization gate held (qore#7880).  See qore_dbg_set_static_var_init_hook()
*/
DLLLOCAL extern std::atomic<void (*)(const void*, int)> qore_static_var_init_hook;
#endif

class QoreVarInfo;

//! Marks a static variable while the current thread runs its initializer (qore#7876)
/** The scopes of a thread form a stack: an initializer can read other variables, whose initializers then run in the
    same thread.  An initializer that reads its own variable reads its current value instead of running again.
*/
class StaticVarInitScope {
public:
    DLLLOCAL explicit StaticVarInitScope(const QoreVarInfo* var);
    DLLLOCAL ~StaticVarInitScope();

    StaticVarInitScope(const StaticVarInitScope&) = delete;
    StaticVarInitScope& operator=(const StaticVarInitScope&) = delete;

    //! returns true if the current thread is running the initializer of \a var
    DLLLOCAL static bool running(const QoreVarInfo* var);

private:
    const QoreVarInfo* var;
    const StaticVarInitScope* next;
};

class QoreVarInfo : public QoreMemberInfoBaseAccess {
public:
    mutable QoreVarRWLock rwl;
    QoreLValueGeneric val;
    bool finalized;
    //! set once the variable has been initialized: its initial value is stored (qore#7876)
    /** Set under the write lock of the variable together with the value (see assignInitFiltered()), so that a copy
        made under the read lock (the import copy of the class) sees either an uninitialized variable or its initial
        value; read without the lock by the fast path of an access, which then reads the value under the lock
    */
    std::atomic<bool> eval_init{false};
    //! the gate of the first-run initialization (qore#7880)
    /** Held by the thread that runs the initializer; a concurrent first access waits for it instead of running the
        initializer itself, as for a C++ function-local static.  A recursive lock with deadlock detection: an
        initializer that reads its own variable does not reach it (see evalInit()), and a cycle of initializers in
        different threads raises THREAD-DEADLOCK instead of hanging
    */
    mutable VRMutex init_gate;
    //! the number of runs of the initializer that ended, guarded by init_gate (qore#7880)
    std::atomic<uint64_t> init_runs{0};
    //! the exceptions of the last run of the initializer that failed, which a first access that waited for it gets;
    //! guarded by init_gate (qore#7880)
    /** Kept, with the values of the exceptions (their descriptions and arguments), until a later run succeeds or the
        variable is destroyed
    */
    QoreException* init_failure = nullptr;
    //! The error of a compiled initializer
    struct AotInitError {
        std::string err;
        std::string desc;
    };
    //! the error of the compiled initializer of the variable that failed, guarded by \a rwl; see setAotInitError()
    std::shared_ptr<const AotInitError> aot_init_error;
    //! set with \a aot_init_error; it only counts while the variable is not initialized
    std::atomic<bool> aot_init_failed{false};
    //! the class that holds the variable, whose Program runs its initializer (see evalInit()); set when the variable
    //! is added to the class or copied with it, and null for a builtin variable, which has no initializer
    const qore_class_private* decl_cls = nullptr;
    // flag telling if the initial value was provided by a builtin class rather than a Qore initializer
    bool builtin_value = false;
    //! set when the variable's value is held in external storage owned by a module
    q_static_var_get_t get_cb = nullptr;
    q_static_var_set_t set_cb = nullptr;
    q_static_var_del_t del_cb = nullptr;
    const void* cb_data = nullptr;
    const QoreClass* cb_cls = nullptr;

    //! the ID of the Program that defines the class, once it has released the value, or 0
    /** See qore_class_private::releaseVarValues(); the name of the class is \a owner_class_name.  The ID is
        compared, not the address, as the address of the deleted Program can be reused by another one.
    */
    std::atomic<qore_program_id_t> released_by_owner_id{0};
    //! the name of the class, for the error that checkOwnerReleased() raises
    const char* owner_class_name = nullptr;

    //! What a static variable of a class of a trusted module records about the module (qore#5664)
    struct TrustedModuleStatic {
        //! the ID of the Program of the module that declares the class, whose code may always write the variable
        qore_program_id_t pgm_id;
        //! the name of the module
        std::string module_name;
        //! the path of the variable, ex: \c "MyModule::MyClass::var"
        std::string path;
    };
    //! Set once for a static variable of a class of a trusted module, and then never changed until it is destroyed
    /** Every Program that imports the module shares the variable; see checkTrustedModuleWrite().  Reads never look at
        it.
    */
    std::atomic<TrustedModuleStatic*> trusted_module{nullptr};

    DLLLOCAL QoreVarInfo(const QoreProgramLocation* loc, const QoreTypeInfo* n_typeinfo = nullptr,
            QoreParseTypeInfo* n_parseTypeInfo = nullptr, QoreValue e = QoreValue(), ClassAccess n_access = Public) :
        QoreMemberInfoBaseAccess(loc, n_typeinfo, n_parseTypeInfo, e, n_access), finalized(false) {
    }

    //! Copies the variable, its value read under the read lock of \a old (qore#7843)
    /** The copy of a class imported into another Program copies its static variables while the code of the source
        Program can assign them; the value is read and referenced with the lock held, as getReferencedValue() does.
    */
    DLLLOCAL QoreVarInfo(const QoreVarInfo& old, ClassAccess n_access = Public)
            : QoreVarInfo(old, n_access, CopyReadLock(old)) {
    }

    //! Makes the parse initialization of the static variable of a builtin class (parseInit()), when it is added
    /** The type of the variable is resolved and its initial value is a value, not code to parse, so nothing is left
        for a parse to initialize: the value is assigned when the class is finalized (qore_class_private::
        finalizeBuiltin()), and parseInit(), which the first reference to the variable in parsed code calls, must not
        reset it afterwards (qore#7541)
    */
    DLLLOCAL void initBuiltin() {
        assert(!QoreMemberInfoBaseAccess::init);
        assert(!parseTypeInfo);
        refreshInitializationFilter();
        val.set(typeInfo);
        QoreMemberInfoBaseAccess::init = true;
    }

    DLLLOCAL ~QoreVarInfo() {
        assert(!val.hasValue());
        setInitFailure(nullptr);
        delete trusted_module.load(std::memory_order_relaxed);
    }

    //! Replaces the exceptions of the last failed run of the initializer (qore#7880); \a e is taken over
    DLLLOCAL void setInitFailure(QoreException* e);

    //! Records that the compiled initializer of the variable failed, or that its value was refused
    /** A variable of a compiled class has no initializer expression: its initializer is run when the module or the
        script is loaded.  Without this record, its next read would take it for a variable declared without an
        initializer and give it no value.  Until an initialization succeeds, each read raises the error instead.
    */
    DLLLOCAL void setAotInitError(const std::string& err, const std::string& desc);

    //! Returns true if the compiled initializer of the variable failed and the variable is not initialized
    DLLLOCAL bool hasAotInitError() const {
        return aot_init_failed.load(std::memory_order_acquire) && !eval_init.load(std::memory_order_acquire);
    }

    //! Records that the variable belongs to a class of a trusted module; the first record is kept
    /** @param pgm_id the ID of the module's Program
        @param module_name the name of the module, or nullptr if unknown
        @param class_path the path of the class, ex: \c "MyModule::MyClass"
        @param var_name the name of the variable
    */
    DLLLOCAL void setTrustedModule(qore_program_id_t pgm_id, const char* module_name, const std::string& class_path,
            const char* var_name);

    //! Checks a write to the variable when it belongs to a class of a trusted module (qore#5664)
    /** The code of the module's Program may always write it; the code of another Program may not when that Program
        is sandboxed or has \c PO_NO_PROCESS_CONTROL set (see qore_program_private::restrictsModuleVarWrites())

        @param lvh the helper resolving the variable: one that only reads it is not refused (see
        LValueHelper::ReadAccess)

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkTrustedModuleWrite(LValueHelper& lvh) const {
        TrustedModuleStatic* tm = trusted_module.load(std::memory_order_acquire);
        return tm ? checkTrustedModuleWriteIntern(*tm, lvh) : 0;
    }

    //! Raises \c MODULE-VARIABLE-READ-ONLY and returns -1 if the current code may not remove the variable's value
    DLLLOCAL int checkTrustedModuleRemove(ExceptionSink* xsink) const;

    //! Raises \c MODULE-VARIABLE-READ-ONLY and returns -1 if the code of \a writer may not write the variable
    /** For code that writes for another Program, such as the reflection API (see
        QoreExternalStaticMember::setValue())
    */
    DLLLOCAL int checkTrustedModuleWriter(const QoreProgram* writer, ExceptionSink* xsink) const;

#ifdef DEBUG
    //! Replaces the value of the variable with \a v if its write lock is free; for tests (qore#7843)
    /** @return true if the value was replaced; false if the lock is held, in which case \a v is released
    */
    DLLLOCAL bool dbgTryReplaceValue(QoreValue v, ExceptionSink* xsink);
#endif

private:
    //! Holds the read lock of the variable copied for the whole copy (qore#7843)
    struct CopyReadLock {
        QoreAutoVarRWReadLocker al;

        DLLLOCAL explicit CopyReadLock(const QoreVarInfo& old) : al(old.rwl) {
#ifdef DEBUG
            if (void (*hook)(const void*) = qore_static_var_copy_hook.load(std::memory_order_acquire)) {
                hook(&old);
            }
#endif
        }
    };

    //! Copies the variable with the read lock of \a old held by \a lock, which lives until the copy is made
    DLLLOCAL QoreVarInfo(const QoreVarInfo& old, ClassAccess n_access, const CopyReadLock&)
            : QoreMemberInfoBaseAccess(old, n_access), val(old.val), finalized(old.finalized),
            eval_init(old.eval_init.load(std::memory_order_relaxed)),
            aot_init_error(old.aot_init_error),
            aot_init_failed(old.aot_init_failed.load(std::memory_order_relaxed)),
            builtin_value(old.builtin_value),
            // an imported copy reads and writes the same external storage as the original; del_cb is deliberately
            // not copied, since the module data belongs to the variable the module registered
            get_cb(old.get_cb), set_cb(old.set_cb), cb_data(old.cb_data), cb_cls(old.cb_cls) {
    }

    DLLLOCAL int checkTrustedModuleWriteIntern(const TrustedModuleStatic& tm, LValueHelper& lvh) const;
    //! Returns true if the current code may not write the variable of a class of a trusted module
    DLLLOCAL bool trustedModuleWriteRestricted(const TrustedModuleStatic& tm) const;
    //! Returns true if the code of \a writer may not write the variable of a class of a trusted module
    DLLLOCAL static bool trustedModuleWriteRestrictedFor(const TrustedModuleStatic& tm, const QoreProgram* writer);

public:

    //! evaluates the variable's initializer if it has not been evaluated yet
    /** @param name the variable's name, for error messages
        @param xsink receives the initializer's exceptions
        @param defer_pending true only at parse commit: an initializer that reads a symbol which is not available
        yet (an external stub constant, or a sibling AOT symbol linked later -- see
        qore_is_deferred_runtime_init_exception()) is left unevaluated instead of failing, and is evaluated by its
        first read; a read passes false, so a symbol that is still unavailable then is reported to the reader
        instead of the read returning a value that was never assigned

        @return 0 for OK (including a deferred initializer), -1 if an exception was raised; the variable is marked
        initialized only when its initializer succeeds
    */
    DLLLOCAL int evalInit(const char* name, ExceptionSink* xsink, bool defer_pending = false);

    //! see initForRead()
    DLLLOCAL int initForReadIntern(ExceptionSink* xsink);

    //! assigns the initial value after applying the declared type's input conversion
    /** takes ownership of the value in all cases

        @return 0 for OK, -1 if an exception was raised
    */
    /** @param from_initializer true when called by evalInit() with the value of the initializer: the value is then
        stored only if the variable is not initialized and its value has not been released, and the variable is
        marked initialized with it (qore#7876)
    */
    DLLLOCAL int assignInitFiltered(const char* name, QoreValue v, ExceptionSink* xsink, bool from_initializer = false);

#ifdef DEBUG
    DLLLOCAL void del() {
        assert(!val.hasValue());
        QoreMemberInfoBaseAccess::del();
    }
#endif

    DLLLOCAL void clear(ExceptionSink* xsink) {
        ValueHolder tmp(xsink);
        QoreAutoVarRWWriteLocker al(rwl);
        if (!finalized)
            finalized = true;
        tmp = val.removeValue(true);
    }

    //! releases the module data registered with an accessor-backed variable
    DLLLOCAL void delAccessorData() {
        if (del_cb) {
            assert(cb_cls);
            del_cb(*cb_cls, cb_data);
            del_cb = nullptr;
            get_cb = nullptr;
            set_cb = nullptr;
            cb_data = nullptr;
        }
    }

    DLLLOCAL void delVar(ExceptionSink* xsink) {
        delAccessorData();
#ifdef DEBUG
        QoreMemberInfoBaseAccess::del();
#else
        del();
#endif
        val.removeValue(true).discard(xsink);
    }

    DLLLOCAL AbstractQoreNode* assignInit(QoreValue v) {
        // try to set an optimized value type for the value holder if possible
        val.set(getTypeInfo());
        return val.assignInitial(v);
    }

    //! removes the variable's value for the remove and delete operators; the removed value is held by \a lvrh
    /** A variable whose value is held in external storage is read through its accessor, and no value is written back
        through it, as for an assignment; see getLValue()
    */
    DLLLOCAL void remove(LValueRemoveHelper& lvrh);

    //! Records that the Program that defines the class has released the value
    /** Called before the value is released under the variable's lock, so a thread that takes the lock afterwards
        sees the record
    */
    DLLLOCAL void setOwnerReleased(qore_program_id_t owner_id, const char* class_name) {
        assert(owner_id);
        owner_class_name = class_name;
        released_by_owner_id.store(owner_id, std::memory_order_release);
    }

    //! Returns true if the variable cannot be accessed by the calling Program; see checkOwnerReleased()
    DLLLOCAL bool isOwnerReleasedForCaller() const;

    //! Raises a PROGRAM-ERROR if the variable is accessed by a Program other than the one defining its class after
    //! that Program has released its value
    /** The code of the class cannot run in another Program once its Program has been deleted, and neither can its
        static variables be accessed; the Program defining the class sees NOTHING, as when it has released any value

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int checkOwnerReleased(const char* name, ExceptionSink* xsink) const;

    DLLLOCAL int getLValue(LValueHelper& lvh, const char* name = "<static variable>") {
        // checked before evalInit(), which runs the initializer, and again under the lock (see below)
        if (checkOwnerReleased(name, lvh.vl.xsink)) {
            return -1;
        }
        // a static variable of a class of a trusted module is shared by every Program that imports it (qore#5664)
        if (checkTrustedModuleWrite(lvh)) {
            return -1;
        }
        if (get_cb) {
            if (checkFinalized(lvh.vl.xsink)) {
                return -1;
            }
            // the value lives in external storage: the assignment is made to a temporary value that is written
            // back through the accessor when the lvalue is released
            return lvh.setStaticVarAccessorLValue(*this);
        }
        if (!eval_init.load(std::memory_order_acquire) && evalInit(name, lvh.vl.xsink)) {
            return -1;
        }
        lvh.setAndLock(rwl);
        // the defining Program can have released the value since the first check: it marks the variable before it
        // finalizes it under the lock, so the access raises the same error as above
        if (checkOwnerReleased(name, lvh.vl.xsink) || checkFinalized(lvh.vl.xsink)) {
            return -1;
        }
        lvh.setValue(val, getTypeInfo());
        return 0;
    }

    //! prepares the variable's value holder for a variable declared without an initializer
    /** The variable starts as NOTHING, as every other variable without an initializer does, whatever its type; only
        the value holder's optimized type is set.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int init(ExceptionSink* xsink) {
        val.set(getTypeInfo());
        return 0;
    }

    // can be called during parse initialization, in which case the variable must be initialized first
    DLLLOCAL QoreValue getReferencedValue(const char* name, ExceptionSink* xsink) {
        if (checkOwnerReleased(name, xsink)) {
            return QoreValue();
        }
        if (get_cb) {
            return getAccessorValue(xsink);
        }
        if (!eval_init.load(std::memory_order_acquire) && evalInit(name, xsink)) {
            return QoreValue();
        }
        QoreAutoVarRWReadLocker al(rwl);
        // the defining Program can have released the value since the first check; see getLValue()
        if (checkOwnerReleased(name, xsink)) {
            return QoreValue();
        }
        return val.getReferencedValue();
    }

    //! reads the value from external storage; returns a new reference
    DLLLOCAL QoreValue getAccessorValue(ExceptionSink* xsink) const {
        assert(get_cb && cb_cls);
        // the accessor is builtin code of the class: refused as a builtin static method of the class is (qore#8026)
        if (checkAccessorDomain(xsink)) {
            return QoreValue();
        }
        ValueHolder rv(get_cb(*cb_cls, cb_data, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        // the declared type applies to a value from external storage as it does to one assigned in Qore code
        if (QoreTypeInfo::hasType(getTypeInfo())) {
            QoreTypeInfo::acceptInputMember(getTypeInfo(), "<static variable>", *rv, xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    //! writes the value to external storage, taking ownership of \a v
    DLLLOCAL void setAccessorValue(QoreValue v, ExceptionSink* xsink) const {
        assert(set_cb && cb_cls);
        // the accessor takes ownership of the value, which a refused write releases (qore#8026)
        if (checkAccessorDomain(xsink)) {
            v.discard(xsink);
            return;
        }
        set_cb(*cb_cls, cb_data, v, xsink);
    }

    //! refuses the accessors to code that may not run the builtin code of the class (qore#8026)
    /** see qore_check_builtin_member_code_domain(); @return 0 for OK, -1 if refused (an exception was raised)
    */
    DLLLOCAL int checkAccessorDomain(ExceptionSink* xsink) const {
        int64 domain = cb_cls->getDomain();
        return domain ? qore_check_builtin_member_code_domain(domain, *cb_cls, nullptr, xsink) : 0;
    }

    //! Returns true if initForRead() would run the initializer
    DLLLOCAL bool isInitPending() const {
        return (exp || hasAotInitError()) && !get_cb && !eval_init.load(std::memory_order_acquire)
            && isParseInitDone()
            && !isOwnerReleasedForCaller();
    }

    //! Runs the initializer if no access to the variable has run it yet, for a read that does not know its name
    /** The initializer of a variable is run when its class is committed or loaded, but it can be left to the first
        access: if it uses a symbol that is linked later, or if the loader of a compiled class finds a constant whose
        conversion to the declared type evaluates other constants (see
        QoreAOTBinaryDeserializer::convertStaticInitialValues()).  getRuntimeReferencedValue() only reads the value, so
        it has to be called after this function in code that can make the first access.

        An initializer that has not been parse-initialized cannot run yet, so the variable has no value then.

        @return 0 for OK, -1 if the initializer raised an exception; the variable is not initialized then
    */
    DLLLOCAL int initForRead(ExceptionSink* xsink) {
        return isInitPending() ? initForReadIntern(xsink) : 0;
    }

    //! returns the value without raising exceptions: NOTHING if the calling Program cannot access the variable
    /** It does not run the initializer of the variable; see initForRead().  See checkOwnerReleased() for the variant
        raising an exception
    */
    DLLLOCAL QoreValue getRuntimeReferencedValue() const {
        if (isOwnerReleasedForCaller()) {
            return QoreValue();
        }
        if (get_cb) {
            ExceptionSink xsink;
            ValueHolder rv(getAccessorValue(&xsink), &xsink);
            // this API cannot report an exception; a failed read yields no value, as an unset variable does
            xsink.clear();
            return rv.release();
        }
        QoreAutoVarRWReadLocker al(rwl);
        return isOwnerReleasedForCaller() ? QoreValue() : val.getReferencedValue();
    }

    //! as getRuntimeReferencedValue(), for the value as an integer
    DLLLOCAL int64 getAsBigInt() const {
        if (isOwnerReleasedForCaller()) {
            return 0;
        }
        if (get_cb) {
            ExceptionSink xsink;
            ValueHolder v(getAccessorValue(&xsink), &xsink);
            xsink.clear();
            return v->getAsBigInt();
        }
        QoreAutoVarRWReadLocker al(rwl);
        return isOwnerReleasedForCaller() ? 0 : val.getAsBigInt();
    }

    //! as getRuntimeReferencedValue(), for the value as a number
    DLLLOCAL double getAsFloat() const {
        if (isOwnerReleasedForCaller()) {
            return 0;
        }
        if (get_cb) {
            ExceptionSink xsink;
            ValueHolder v(getAccessorValue(&xsink), &xsink);
            xsink.clear();
            return v->getAsFloat();
        }
        QoreAutoVarRWReadLocker al(rwl);
        return isOwnerReleasedForCaller() ? 0 : val.getAsFloat();
    }

    //! as getRuntimeReferencedValue(), for the value as a boolean
    DLLLOCAL bool getAsBool() const {
        if (isOwnerReleasedForCaller()) {
            return false;
        }
        if (get_cb) {
            ExceptionSink xsink;
            ValueHolder v(getAccessorValue(&xsink), &xsink);
            xsink.clear();
            return v->getAsBool();
        }
        QoreAutoVarRWReadLocker al(rwl);
        return isOwnerReleasedForCaller() ? false : val.getAsBool();
    }

    DLLLOCAL int parseInit(const char* name);

protected:
    DLLLOCAL int checkFinalized(ExceptionSink* xsink) const {
        if (finalized) {
            xsink->raiseException("DESTRUCTOR-ERROR", "illegal class static variable assignment after second phase "
                "of variable destruction");
            return -1;
        }
        return 0;
    }
};

//! A member of a QoreMemberMapBase: its name, its info and the length of its name (qore#7194)
template <typename T>
struct QoreMemberListElement {
    //! the name, owned by the map
    char* first;
    //! the info, owned by the map
    T* second;
    //! the length of the name, so that a lookup compares the names without strcmp() (qore#7194)
    size_t len;

    DLLLOCAL QoreMemberListElement(char* first, T* second) : first(first), second(second), len(strlen(first)) {
    }
};

template <typename T>
class QoreMemberMapBase {
public:
    typedef QoreMemberListElement<T> member_list_element_t;
    //typedef std::deque<member_list_element_t> member_list_t;
    typedef std::list<member_list_element_t> member_list_t;
    typedef typename member_list_t::iterator iterator;
    typedef typename member_list_t::const_iterator const_iterator;
    member_list_t member_list;

    DLLLOCAL ~QoreMemberMapBase() {
        for (auto& i : member_list) {
            //printd(5, "QoreMemberMap::~QoreMemberMap() this: %p freeing member %p '%s'\n", this, i->second, i->first);
            // the key is allocated normally in the scanner, and must be freed manually here
            free(i.first);
            delete i.second;
        }
        member_list.clear();
    }

    DLLLOCAL bool inList(const char* name) const {
        return (bool)find(name);
    }

    //! returns the member with the name \a name, or nullptr
    /** Not inline: the paths of a member access, which are inlined, use find(const char*, size_t); the other callers
        share this copy, so that the inline comparison of the names is not copied into each of them (qore#7194)
    */
    DLLLOCAL QORE_INTERN_NOINLINE T* find(const char* name) const {
        return find(name, strlen(name));
    }

    //! returns the member with the name \a name of \a len bytes, or nullptr
    DLLLOCAL T* find(const char* name, size_t len) const {
        assert(strlen(name) == len);
        typename member_list_t::const_iterator i =
            std::find_if(member_list.begin(), member_list.end(), [name, len](const member_list_element_t& e)
                -> bool {QORE_CLASS_HIERARCHY_STEP(); return qore_key_equal(e.first, e.len, name, len); });
        return i == member_list.end() ? nullptr : i->second;
    }

    DLLLOCAL T* replace(const char* name, T* info) {
        size_t len = strlen(name);
        typename member_list_t::iterator i =
            std::find_if(member_list.begin(), member_list.end(), [name, len](const member_list_element_t& e)
                -> bool {return qore_key_equal(e.first, e.len, name, len); });
        assert(i != member_list.end());
        T* rv = i->second;
        i->second = info;
        return rv;
    }

    DLLLOCAL bool empty() const {
        return member_list.empty();
    }

    DLLLOCAL void addNoCheck(char* name, T* info) {
        assert(name);
        assert(info);
        assert(!inList(name));
        member_list.emplace_back(name, info);
    }

    DLLLOCAL void addNoCheck(std::pair<char*, T*> pair) {
        addNoCheck(pair.first, pair.second);
    }

    DLLLOCAL void moveAllTo(QoreMemberMapBase<T>& dest) {
        dest.member_list.insert(dest.member_list.end(), member_list.begin(), member_list.end());
        member_list.clear();
    }

    DLLLOCAL size_t size() const {
        return member_list.size();
    }
};

#ifdef DEBUG
//! debug builds: throws std::bad_alloc at the armed step of the index builds of member maps (qore#7701); see
//! qore_dbg_member_map_faults()
DLLLOCAL void qore_member_index_fault_point();
#define QORE_MEMBER_INDEX_FAULT_POINT() qore_member_index_fault_point()
#else
#define QORE_MEMBER_INDEX_FAULT_POINT()
#endif

//! The members of a class (#6272)
/** The members are kept in a list, whose order the AOT serializer, the signatures and reflection rely on.  Once the
    class's members are frozen (freeze(): when the class is committed, published or copied), find() reads an index by
    name instead of searching the list; the index is built once from the complete list and never changed afterwards,
    and it is published with an atomic pointer, so readers that run concurrently with each other need no lock.  The
    list is changed only through this class: each change asserts in debug builds that the members are not frozen.  A
    change after the freeze (not expected; a module adding a member to a published class would make one) builds a
    new index and publishes it; the replaced index is kept until the map is destroyed, so that a reader that loaded it
    never reads freed memory.  See design/self-member-binding.md.

    The members that readers use are those of a generation (MemberGen): the list of the map itself until the members
    of a published class are built again (publishGeneration(), qore#7701: a builtin subclass created while its parent
    class still got base classes gets the members of the later ancestors when the parent class is complete); the new
    list is then a generation of its own, published with release stores of the generation and of its list (getList()
    reads the list with one load), and the replaced ones are kept with their members until the map is destroyed, so
    that a reader that holds one (an iterator, or a member found in it) never reads freed memory.  A map whose members
    were built again always has an index, whatever its size (see makeIndex()): find() searches the map's own list only
    when it finds no index, so that the lookup of a map whose members are never built again (every user class) reads
    that list directly, without loading the current generation, and a reader that finds no index reads the members of
    the first generation, which are kept.
*/
class QoreMemberMap : protected QoreMemberMapBase<QoreMemberInfo> {
public:
    typedef QoreMemberMapBase<QoreMemberInfo> base_t;
    using base_t::member_list_t;
    using base_t::member_list_element_t;
    using base_t::iterator;
    using base_t::const_iterator;

    //! the smallest number of members for which a frozen map builds an index; below it the linear search is cheaper
    static constexpr size_t IndexThreshold = 8;

    DLLLOCAL QoreMemberMap() = default;
    DLLLOCAL QoreMemberMap(const QoreMemberMap&) = delete;
    DLLLOCAL QoreMemberMap& operator=(const QoreMemberMap&) = delete;

    DLLLOCAL ~QoreMemberMap() {
        delete index.load(std::memory_order_relaxed);
        // the generations built again free their members (OwnedMemberGen), the base class frees those of the map's
        // own list
    }

    //! Returns the members in their order; read-only
    /** The list of the current generation: a reader that keeps it (or an iterator into it) can read it as long as the
        map exists
    */
    DLLLOCAL const member_list_t& getList() const {
        return *cur_list.load(std::memory_order_acquire);
    }

    //! Returns the members that were not added at the start of the list, as a range of one generation
    /** members imported from base classes are added at the start of the list, so the members declared in the class
        are all after this position; in a deep hierarchy, a class has many more imported members than declared ones
        (issue #6106)
    */
    DLLLOCAL std::pair<const_iterator, const_iterator> localRange() const {
        const MemberGen* g = gen.load(std::memory_order_acquire);
        return {endOfFront(*g), g->list->cend()};
    }

    //! returns true if the map has no members
    DLLLOCAL bool empty() const {
        return getList().empty();
    }

    //! returns the number of members
    DLLLOCAL size_t size() const {
        return getList().size();
    }

    //! Returns the member with the given name, or nullptr
    /** Not inline: the paths of a member access, which are inlined, use find(const char*, size_t); the other callers
        share this copy, so that the inline search is not copied into each of them (qore#7194)
    */
    DLLLOCAL QORE_INTERN_NOINLINE QoreMemberInfo* find(const char* name) const {
        return find(name, strlen(name));
    }

    //! Returns the member with the name \a name of \a len bytes, or nullptr
    /** Small, so that it is inlined as the linear search was: the lookup of the index, which is larger, is a call
        (an inlined hash table lookup made the callers call find() instead, which cost each write of a member of a
        small class about 20 instructions)

        Without an index, the members are those of the map's own list (the first generation): a map whose members
        were built again always has an index (see makeIndex()), so the list is read directly, without loading the
        current generation (qore#7701)
    */
    DLLLOCAL QoreMemberInfo* find(const char* name, size_t len) const {
        if (const MemberIndex* idx = index.load(std::memory_order_acquire)) {
            return findIndexed(*idx, name, len);
        }
        return findInList(member_list, name, len);
    }

    DLLLOCAL bool inList(const char* name) const {
        return (bool)find(name);
    }

    //! Freezes the members: builds the index once the list is complete (#6272)
    /** Called when the class is committed (user classes), published (builtin classes) or copied; idempotent.

        Strong exception guarantee: the index is built before anything changes, so that a map whose members were
        built again keeps its index if the new one cannot be built (qore#7701)

        @param assume_internal true if the members can be built again with those of later ancestors once the map is
        published (qore#7701): hasInternalEntries() is then true from the start, so that a reader that loads the flag
        before it finds a member is never given a false one for a member of a later generation (the flag is never
        cleared for a published map, see publishGeneration())
    */
    DLLLOCAL void freeze(bool assume_internal = false) {
        if (frozen) {
            return;
        }
        bool sticky = internal_sticky || assume_internal;
        PreparedIndex p = prepareIndex(*writerGen().list, nullptr, sticky);
        internal_sticky = sticky;
        // the index of the parse (see afterChange()) had no other reader: it is deleted, as the map is not frozen yet
        publishPrepared(p);
        frozen = true;
    }

    DLLLOCAL bool isFrozen() const {
        return frozen;
    }

    //! Returns true if find() reads an index
    DLLLOCAL bool isIndexed() const {
        return index.load(std::memory_order_acquire) != nullptr;
    }

    //! Returns true if the frozen map has a private:internal member, or an entry for one of a parent class
    /** Without one, every member of the class is held in the object's main data and is accessible from the class's
        code, so the storage context of a member is the main data in every class context (#6272); false before the
        freeze.
    */
    DLLLOCAL bool hasInternalEntries() const {
        return has_internal_entries.load(std::memory_order_acquire);
    }

    //! moves the members of the map's own list to \a dest; only for a map whose members were never built again
    DLLLOCAL void moveAllTo(base_t& dest) {
        assert(owned_gens.empty());
        base_t::moveAllTo(dest);
    }
    DLLLOCAL void moveAllTo(QoreClass* qc, ClassAccess access);

    //! adds a member at the end of the list; see addEntry() for the exception guarantee
    DLLLOCAL void addNoCheck(char* name, QoreMemberInfo* info) {
        assert(info->getClass());
        assertChangeAllowed();
        addEntry(name, info, false);
    }

    //! adds a member of a declaration's pending map, whose info has no class yet (see MemberList in the parser)
    DLLLOCAL void addNoCheck(std::pair<char*, QoreMemberInfo*> pair) {
        assertChangeAllowed();
        addEntry(pair.first, pair.second, false);
    }

    //! adds a member imported from a base class at the start of the list; see addEntry() for the exception guarantee
    /** Only for a map that is not frozen (a class that is parsed or built, or a map in which the members of a class
        are built again): the number of the members imported, which it changes, is read without a lock by the
        readers of a published map (localRange())
    */
    DLLLOCAL void addInheritedNoCheck(char* name, QoreMemberInfo* info) {
        assert(!frozen);
        assertChangeAllowed();
        addEntry(name, info, true);
    }

    //! returns an iterator to the first member that was not added at the start of the list
    /** see localRange(), which returns it with the end of the same generation's list, as a reader of a published map
        must use
    */
    DLLLOCAL const_iterator endOfFront() const {
        return endOfFront(*gen.load(std::memory_order_acquire));
    }

    //! removes the members of a declaration's pending map, whose members have been moved to a class
    DLLLOCAL void clearList() {
        assert(!frozen);
        assert(owned_gens.empty());
        member_list.clear();
        delete index.exchange(nullptr, std::memory_order_acq_rel);
        gen0.num_front = 0;
    }

    //! replaces the value of a member; the name, which the index refers to, is kept
    /** Only for a map that is not frozen (a class that is parsed or built, or a map in which the members of a class
        are built again): the caller frees the member replaced, which a reader of a published map could still use.

        The map is left unchanged if the index cannot be updated: the caller keeps \a info.  A map that publishes its
        index (publishesIndex(): here, one whose members were built again) publishes the new index, with \a info,
        before the list refers to \a info (qore#7701)
    */
    DLLLOCAL QoreMemberInfo* replace(const char* name, QoreMemberInfo* info) {
        assert(!frozen);
        assertChangeAllowed();
        member_list_t& l = *writerGen().list;
        size_t len = strlen(name);
        iterator i = std::find_if(l.begin(), l.end(), [name, len](const member_list_element_t& e) -> bool {
            return qore_key_equal(e.first, e.len, name, len);
        });
        assert(i != l.end());
        QoreMemberInfo* rv = i->second;
        if (publishesIndex()) {
            PreparedIndex p = prepareIndex(l, nullptr, internal_sticky);
            if (p.idx) {
                MemberIndex::iterator ii = p.idx->find(std::string_view(i->first, i->len));
                assert(ii != p.idx->end());
                ii->second = info;
            }
            // the flag of the list with \a info in place of the member it replaces
            p.internal = internal_sticky || isInternal(info) || hasInternal(l, &*i);
            publishPrepared(p);
            i->second = info;
            return rv;
        }
        i->second = info;
        try {
            afterChange();
        } catch (...) {
            i->second = rv;
            throw;
        }
        return rv;
    }

    //! frees the members and empties the map, when the class is retired (no reference to it is left)
    DLLLOCAL void clearAndFree() {
        // no reader is left (see qore_class_private::retireTypeOwner()); the generations built again free their
        // members
        gen.store(&gen0, std::memory_order_relaxed);
        cur_list.store(&member_list, std::memory_order_relaxed);
        owned_gens.clear();
        for (auto& i : member_list) {
            free(i.first);
            delete i.second;
        }
        member_list.clear();
        // the index referred to the freed names
        delete index.exchange(nullptr, std::memory_order_acq_rel);
        retired_indexes.clear();
        frozen = false;
        gen0.num_front = 0;
        has_internal_entries.store(false, std::memory_order_relaxed);
        internal_sticky = false;
    }

    //! Publishes the members of \a staging as the new generation of the map (qore#7701)
    /** \a staging is an unfrozen map with the members built again (the copies of the class's own members and the
        members imported from its parent classes, see qore_class_private::rebuildBuiltinMembers()); its members are
        moved to the new generation, which is published with its index, and \a staging is left empty.  The current
        generation and its index are kept, with their members, until the map is destroyed: readers can still hold
        them.  The allocations are made first: if one fails, the map and \a staging are unchanged.

        Only one thread changes the map (the caller serializes the completions of the members of classes).
    */
    DLLLOCAL void publishGeneration(QoreMemberMap& staging);

    DLLLOCAL int parseInit(LocalVar& selfid);

#ifdef DEBUG
    //! debug builds: checks the index against the list; returns an error message, or an empty string
    DLLLOCAL std::string dbgCheckIndex() const;

    //! debug builds: adds a member after the freeze, to test that a new index is published (see addEntry()) while
    //! threads read the members; returns the number of indexes replaced so far
    DLLLOCAL size_t dbgLateAdd(char* name, QoreMemberInfo* info) {
        addEntry(name, info, false);
        return retired_indexes.size();
    }

    //! debug builds: returns the number of generations built again (publishGeneration())
    DLLLOCAL size_t dbgGenerations() const {
        return owned_gens.size();
    }
#endif

private:
    //! compares the names of the index inline (qore#7194)
    struct MemberIndexEq {
        DLLLOCAL bool operator()(std::string_view a, std::string_view b) const {
            return qore_key_equal(a.data(), a.size(), b.data(), b.size());
        }
    };
    typedef std::unordered_map<std::string_view, QoreMemberInfo*, std::hash<std::string_view>, MemberIndexEq>
        MemberIndex;

    //! A list of members and the number of members at its start that were imported from base classes
    struct MemberGen {
        //! the list
        member_list_t* list;
        //! the number of members added at the start of the list (imported from base classes), or -1 if not known
        size_t num_front;
    };

    //! A generation of members built again: it owns its members (qore#7701)
    struct OwnedMemberGen {
        //! frees the members when the generation is destroyed
        base_t members;
        MemberGen gen{&members.member_list, 0};
    };

    //! Returns the member with the name \a name of \a len bytes in the index, or nullptr
    /** Not inline: inlined in find(), its hash table lookup made the linear search of a small map pay for a stack
        frame (qore#7701)
    */
    DLLLOCAL QORE_INTERN_NOINLINE static QoreMemberInfo* findIndexed(const MemberIndex& idx, const char* name,
            size_t len);

    //! Returns the member with the name \a name of \a len bytes in the list \a l, or nullptr
    DLLLOCAL static QoreMemberInfo* findInList(const member_list_t& l, const char* name, size_t len) {
        assert(strlen(name) == len);
        member_list_t::const_iterator i = std::find_if(l.begin(), l.end(),
            [name, len](const member_list_element_t& e) -> bool {
                QORE_CLASS_HIERARCHY_STEP();
                return qore_key_equal(e.first, e.len, name, len);
            });
        return i == l.end() ? nullptr : i->second;
    }

    //! returns the first member of \a g that was not added at the start of its list
    DLLLOCAL static const_iterator endOfFront(const MemberGen& g) {
        if (g.num_front == (size_t)-1) {
            return g.list->cbegin();
        }
        assert(g.num_front <= g.list->size());
        const_iterator i = g.list->cend();
        for (size_t n = g.list->size() - g.num_front; n; --n) {
            --i;
        }
        return i;
    }

    //! returns the generation that the thread that changes the map changes
    DLLLOCAL MemberGen& writerGen() {
        return *gen.load(std::memory_order_relaxed);
    }

    //! returns true if a change of the map builds a new index and publishes it before the list changes
    /** True for a frozen map, which other threads read, and for a map whose members were built again, which must
        always have an index of its current generation (see makeIndex(), qore#7701)
    */
    DLLLOCAL bool publishesIndex() const {
        return frozen || !owned_gens.empty();
    }

    //! adds a member at the start (\a front) or at the end of the list of the current generation
    /** The node of the new entry is allocated first, and spliced into the list without allocating.  A map that
        publishes its index (publishesIndex()) builds the new index with the new member and publishes it before the
        member is added to the list: all or nothing (strong exception guarantee, qore#7701), as find() only searches
        the index of such a map, and a reader that finds the new member in the index before the list has it is given
        a member that is kept.  The index of a map that is parsed is changed after the member is added (afterChange()),
        which drops the index if it cannot be updated: find() then searches the list, which has the member (basic
        guarantee); the caller frees \a name and \a info if the list does not have them.
    */
    DLLLOCAL void addEntry(char* name, QoreMemberInfo* info, bool front) {
        assert(name);
        assert(info);
        assert(!inList(name));
        MemberGen& g = writerGen();
        member_list_t tmp;
        tmp.emplace_back(name, info);
        if (publishesIndex()) {
            PreparedIndex p = prepareIndex(*g.list, &tmp.front(), internal_sticky);
            publishPrepared(p);
            spliceEntry(g, tmp, front);
            return;
        }
        spliceEntry(g, tmp, front);
        afterChange(name, info);
    }

    //! moves the entry of \a tmp to the start (\a front) or to the end of the list of \a g; does not throw
    DLLLOCAL static void spliceEntry(MemberGen& g, member_list_t& tmp, bool front) {
        if (front) {
            g.list->splice(g.list->begin(), tmp);
            if (g.num_front != (size_t)-1) {
                ++g.num_front;
            }
        } else {
            g.list->splice(g.list->end(), tmp);
        }
    }

    //! A new index, and the internal-member flag for it, made before the map changes (prepareIndex())
    struct PreparedIndex {
        //! the new index, or nullptr if the map has none
        std::unique_ptr<MemberIndex> idx;
        //! the value of has_internal_entries for the new members
        bool internal;
    };

    //! makes the index of the list \a l with the entry \a add added, if any, and the room to keep the current one
    /** The index is made if the list will have at least IndexThreshold members, or if the members were built again;
        nothing of the map changes, so that the caller changes it only once the allocations are made

        @param l the list of the current generation
        @param add an entry to add to the index, or nullptr
        @param sticky the value of internal_sticky for the new members
    */
    DLLLOCAL PreparedIndex prepareIndex(const member_list_t& l, const member_list_element_t* add, bool sticky) {
        PreparedIndex p;
        p.internal = sticky || hasInternal(l) || (add && isInternal(add->second));
        size_t n = l.size() + (add ? 1 : 0);
        if (!owned_gens.empty() || n >= IndexThreshold) {
            p.idx.reset(new MemberIndex);
            p.idx->reserve(n);
            for (auto& i : l) {
                p.idx->emplace(std::string_view(i.first, i.len), i.second);
            }
            if (add) {
                p.idx->emplace(std::string_view(add->first, add->len), add->second);
            }
            QORE_MEMBER_INDEX_FAULT_POINT();
        }
        retired_indexes.reserve(retired_indexes.size() + 1);
        return p;
    }

    //! publishes the index made by prepareIndex(); does not throw
    /** The internal-member flag is published before the index that holds the new member, so that a reader that finds
        the member through the index also sees the flag that it requires (a fold of the lookup is only made without
        internal entries).  The index replaced is kept for the readers of a frozen map (prepareIndex() made the room
        for it), and deleted otherwise, as the map has no other reader then
    */
    DLLLOCAL void publishPrepared(PreparedIndex& p) {
        has_internal_entries.store(p.internal, std::memory_order_release);
        const MemberIndex* old = index.exchange(p.idx.release(), std::memory_order_acq_rel);
        if (old) {
            if (frozen) {
                retired_indexes.emplace_back(old);
            } else {
                delete old;
            }
        }
    }

    //! the map's own list (the list of the base class) and the number of members at its start imported from base
    //! classes
    MemberGen gen0{&member_list, 0};
    //! the generation that readers use: gen0, or the newest generation built again (publishGeneration()); localRange()
    //! reads the list and the number of imported members of one generation through it
    std::atomic<MemberGen*> gen{&gen0};
    //! the list of the generation that readers use (MemberGen::list of gen), published after the generation: getList()
    //! and find() read it with one load (qore#7701)
    std::atomic<const member_list_t*> cur_list{&member_list};
    //! the generations built again, the newest last; kept with their members for readers that loaded them
    std::vector<std::unique_ptr<OwnedMemberGen>> owned_gens;
    //! the index of a frozen map with at least IndexThreshold members, or nullptr
    std::atomic<const MemberIndex*> index{nullptr};
    //! indexes replaced by a change after the freeze; kept for readers that loaded them
    std::vector<std::unique_ptr<const MemberIndex>> retired_indexes;
    bool init = false;
    //! true once the members are frozen (freeze())
    bool frozen = false;
    //! true if the frozen map has an entry of a private:internal member (hasInternalEntries()); read without a lock
    std::atomic<bool> has_internal_entries{false};
    //! true if has_internal_entries stays set whatever the members are: for a map whose members can be built again
    //! (freeze(true)) or were (publishGeneration()), whose older generations a reader can still use (qore#7701)
    bool internal_sticky = false;

    //! A change of a frozen map: legal, as a module can add a builtin member to a class it has published
    /** module-jni adds the fields of a Java class to its QoreClass when the class is first used, after it is published
        (QoreClass::addBuiltinMemberWithAccessors()).  The change publishes a new index (addEntry()), which readers
        load atomically, before the list changes; the indexes it replaces are kept until the map is destroyed, as a
        reader can still hold one.  The member list itself is changed as it was before the index (#6272): a module
        adds members to a published class before code that uses the new members can run, and serializes its own
        additions to one class.
    */
    DLLLOCAL void assertChangeAllowed() const {
    }

    //! returns true if the member needs the storage context of a class (see hasInternalEntries())
    DLLLOCAL static bool isInternal(const QoreMemberInfo* info) {
        return info && (info->access == Internal || info->access == Inaccessible || info->getContextSize());
    }

    //! returns true if the members of the list need the storage context of a class (see hasInternalEntries())
    /** @param l the list
        @param skip an entry of the list that is not checked (one that is replaced), or nullptr
    */
    DLLLOCAL static bool hasInternal(const member_list_t& l, const member_list_element_t* skip = nullptr) {
        for (auto& i : l) {
            if (&i != skip && isInternal(i.second)) {
                return true;
            }
        }
        return false;
    }

    //! returns a new index of the members of \a l, or nullptr if it has fewer than IndexThreshold members and
    //! \a always is false
    /** \a always is true for the members of a map whose members were built again (publishGeneration()): find()
        searches the map's own list, the first generation, when it finds no index (qore#7701)
    */
    DLLLOCAL static MemberIndex* makeIndex(const member_list_t& l, bool always) {
        if (!always && l.size() < IndexThreshold) {
            return nullptr;
        }
        std::unique_ptr<MemberIndex> idx(new MemberIndex);
        idx->reserve(l.size());
        for (auto& i : l) {
            idx->emplace(std::string_view(i.first, i.len), i.second);
        }
        QORE_MEMBER_INDEX_FAULT_POINT();
        return idx.release();
    }

    //! updates the index after a change; \a name and \a info are those of an added member, if any
    /** After the freeze, a new index is published.  Before it, the map is only read by the thread that parses its
        class, and a long map (a class in a deep hierarchy has the members of all of its ancestors) is indexed so that
        a member is not found by searching the list: the index is changed in place, without publishing a copy for
        each change, which would take time that grows with the square of the number of members (issue #6106)

        Only for a map that does not publish its index: a frozen map, or a map whose members were built again,
        publishes a new one before its list changes (addEntry(), replace(), qore#7701)
    */
    DLLLOCAL void afterChange(const char* name = nullptr, QoreMemberInfo* info = nullptr) {
        assert(!publishesIndex());
        const member_list_t& l = *writerGen().list;
        if (l.size() < IndexThreshold) {
            return;
        }
        MemberIndex* idx = const_cast<MemberIndex*>(index.load(std::memory_order_relaxed));
        if (idx && name && idx->size() + 1 == l.size()) {
            try {
                QORE_MEMBER_INDEX_FAULT_POINT();
                idx->emplace(std::string_view(name), info);
            } catch (...) {
                delete index.exchange(nullptr, std::memory_order_acq_rel);
                throw;
            }
            return;
        }
        if (!idx) {
            idx = new MemberIndex;
            index.store(idx, std::memory_order_release);
        } else {
            idx->clear();
        }
        // an index that cannot be built is dropped: find() searches the list then (basic guarantee)
        try {
            QORE_MEMBER_INDEX_FAULT_POINT();
            idx->reserve(l.size() * 2);
            for (auto& i : l) {
                idx->emplace(std::string_view(i.first, i.len), i.second);
            }
        } catch (...) {
            delete index.exchange(nullptr, std::memory_order_acq_rel);
            throw;
        }
    }
};

class QoreVarMap : public QoreMemberMapBase<QoreVarInfo> {
public:
    DLLLOCAL void clear(ExceptionSink* xsink) {
        for (member_list_t::reverse_iterator i = member_list.rbegin(), e = member_list.rend(); i != e; ++i) {
            i->second->clear(xsink);
        }
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        for (member_list_t::reverse_iterator i = member_list.rbegin(), e = member_list.rend(); i != e; ++i) {
            i->second->delVar(xsink);
            // the key is allocated normally in the scanner, and must be freed manually here
            free(i->first);
            delete i->second;
        }
        member_list.clear();
    }

    DLLLOCAL void del() {
        for (member_list_t::reverse_iterator i = member_list.rbegin(), e = member_list.rend(); i != e; ++i) {
            assert(!i->second->val.hasValue());
            /*
            // when rolling back a failed parse, vars may have values, but no exception can happen, so xsink can be nullptr
            i->second->delVar(nullptr);
            */
            // the key is allocated normally in the scanner, and must be freed manually here
            free(i->first);
            delete i->second;
        }
        member_list.clear();
    }

    DLLLOCAL void clearNoFree() {
        member_list.clear();
    }

    DLLLOCAL void moveAllTo(QoreClass* qc, ClassAccess access);

    DLLLOCAL void parseCommitRuntimeInit(ExceptionSink* xsink);

private:
    bool init = false;
};

/*
  BCANode
  base class constructor argument node
*/
class BCANode : public FunctionCallBase {
public:
    // set automatically when created
    const QoreProgramLocation* loc;
    qore_classid_t classid = 0;
    //QoreClass* sclass;
    NamedScope* ns;
    char* name;

    LexicalSemanticPolicy semantic_policy;

    // this function takes ownership of n and arg
    DLLLOCAL BCANode(NamedScope* n, QoreParseListNode* n_args, const QoreProgramLocation* loc)
            : FunctionCallBase(n_args), loc(loc), ns(n), name(nullptr) {
        assert(loc->start_line > 0);
    }

    // this function takes ownership of n and arg
    DLLLOCAL BCANode(char* n, QoreParseListNode* n_args, const QoreProgramLocation* loc)
            : FunctionCallBase(n_args), loc(loc), ns(nullptr), name(n) {
        assert(loc->start_line > 0);
    }

    //! AOT constructor: takes pre-resolved classid and evaluated args (no parse_args/name/ns)
    /** Used during AOT binary deserialization to reconstruct BCANode with pre-resolved data.
        Takes ownership of n_args.
    */
    DLLLOCAL BCANode(qore_classid_t n_classid, QoreListNode* n_args,
            const QoreProgramLocation* n_loc = &loc_builtin)
            : FunctionCallBase(nullptr, n_args), loc(n_loc), classid(n_classid),
              ns(nullptr), name(nullptr) {
    }

    DLLLOCAL ~BCANode() {
        delete ns;
        if (name) {
            free(name);
        }
    }

    // resolves classes, parses arguments, and attempts to find constructor variant
    DLLLOCAL int parseInit(const QoreClass& owner);
};

typedef std::vector<BCANode*> bcalist_t;

// BCAList
// base class constructor argument list
// this data structure will not be modified even if the class is copied
// to a subprogram object
class BCAList : public bcalist_t {
public:
   //! Default constructor for building list incrementally (AOT deserialization)
   DLLLOCAL BCAList() {
   }

   DLLLOCAL BCAList(BCANode* n) {
      push_back(n);
   }

   DLLLOCAL ~BCAList() {
      for (bcalist_t::iterator i = begin(), e = end(); i != e; ++i)
         delete *i;
   }

    //! Parse-time selection only; canonical constructors retain their original entry.
    DLLLOCAL bool needsLexicalEntry() const {
        for (auto* call : *this) {
            if (!call->semantic_policy.isDefault()) return true;
        }
        return false;
    }

    //! saves the arguments of the list for the constructors of the base classes of the object
    /** called by the constructor prelude (ConstructorMethodVariant::constructorPreludeImpl()); out of line, so that the
        constructor calls, which inline the prelude, do not grow (qore#8874: the cost of a construction)

        @param thisclass the class of the constructor, for the error of a list that gives arguments to the constructor
        of a class that a builtin constructor of the object has given arguments already
        (QoreObject::execBaseClassConstructors(), qore#8874)

        @return -1 if that error is raised, otherwise 0; an exception raised by the arguments of the list is not
        reported here: the caller tests \a xsink
    */
    DLLLOCAL int execBaseClassConstructorArgs(const QoreClass& thisclass, BCEAList* bceal, ExceptionSink* xsink) const;

    //! as above, with the lexical semantic policy of the call
    DLLLOCAL int execBaseClassConstructorArgs(LexicalSemanticPolicy policy, const QoreClass& thisclass, BCEAList* bceal,
            ExceptionSink* xsink) const;

    //! saves the arguments of the list
    /** @return nullptr, or the node of a class that a builtin constructor of the object has given arguments already: the
        arguments of the list from that node on are not saved
    */
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const BCANode* execBaseClassConstructorArgsImpl(LexicalSemanticPolicy policy, BCEAList* bceal,
            ExceptionSink* xsink) const;
};

typedef std::pair<QoreClass*, bool> class_virt_pair_t;
//typedef std::list<class_virt_pair_t> class_list_t;
typedef std::vector<class_virt_pair_t> class_list_t;

// member initialization list entry
struct member_init_entry_t {
    const char* name;
    const QoreMemberInfo* info;
    const qore_class_private* member_class_ctx;

    DLLLOCAL member_init_entry_t(const char* name, const QoreMemberInfo* info, const qore_class_private* member_class_ctx) :
        name(name), info(info), member_class_ctx(member_class_ctx) {
    }
};

// list of members in initialization order
typedef std::vector<member_init_entry_t> member_init_list_t;

//! A member initialization list with the state computed from it (qore_class_private::getMemberInitState())
/** A class has one of its own (qore_class_private::member_init); a builtin class whose members are built again once
    its parent classes are complete gets a new one, which is published atomically (qore#7701): the list and the state
    computed from it are read together by the code that initializes the members of an object
*/
struct MemberInitGen {
    //! the members to initialize, in hierarchy initialization order
    member_init_list_t list;
    //! the cached result of getMemberInitState() for the list: -1 if not computed yet
    mutable std::atomic<int8_t> code{-1};
};

//! An error found while the ancestors of a class are added with the lock of the registry of ancestries held
/** Under that lock no parse error is raised and no class is marked invalid (see qore_class_private::linkBaseClass(),
    qore#7614): the first error is recorded here and reported by report() once the lock is released
*/
struct AncestryErrorCapture {
    //! the class whose hierarchy is invalid, if any
    QoreClass* invalid = nullptr;
    //! the location of the parse error, if any
    const QoreProgramLocation* loc = nullptr;
    //! the message of the parse error
    std::string msg;
    //! true if an error was recorded
    bool error = false;

    //! records the first error
    DLLLOCAL void set(QoreClass* n_invalid, const QoreProgramLocation* n_loc, std::string&& n_msg) {
        if (error) {
            return;
        }
        error = true;
        invalid = n_invalid;
        loc = n_loc;
        msg = std::move(n_msg);
    }

    //! marks the class invalid and raises the parse error; called without the lock of the registry
    DLLLOCAL void report();
};

// BCSMList: Base Class Special Method List
// unique list of base classes for a class hierarchy to ensure that "special" methods, constructor(), destructor(), copy() - are executed only once
// this class also tracks virtual classes to ensure that they are not inserted into the list in a complex tree and executed here
/** The list can be read by other threads while it is changed (qore#7614): the ancestors of a builtin class that
    inherits a class whose own base classes were still being added are added when the hierarchy of the parent class
    is complete, which can be after the class is in use.  The entries are therefore stored in a block (the entries and
    their count) that never moves or changes in its published part while another thread can read it: an append writes
    the entry after the published ones and then publishes the new count; an append that needs more room, and a
    replacement of the list (replace(), which puts the added ancestors where a build from scratch puts them), publish
    a new block and keep the old one until the list is destroyed when another thread can read the list (shared, or an
    append made by AncestryRegistry::complete() or QoreClass::rescanParents()).  A reader takes a view() of the list, a
    consistent snapshot of the entries of one block.  Changes are serialized by the caller: by the thread building the
    class before it is in use, and under the lock of the registry of ancestries once it can be changed by another
    thread (see qore_class_private::linkBaseClass()).
*/
class BCSMList {
public:
    typedef class_virt_pair_t value_type;
    typedef const class_virt_pair_t* const_iterator;
    typedef std::reverse_iterator<const_iterator> const_reverse_iterator;

    //! A consistent snapshot of the entries of the list
    class View {
    public:
        DLLLOCAL View(const class_virt_pair_t* data, size_t count) : data(data), count(count) {
        }

        DLLLOCAL const_iterator begin() const {
            return data;
        }

        DLLLOCAL const_iterator end() const {
            return data + count;
        }

        DLLLOCAL const_reverse_iterator rbegin() const {
            return const_reverse_iterator(end());
        }

        DLLLOCAL const_reverse_iterator rend() const {
            return const_reverse_iterator(begin());
        }

        DLLLOCAL size_t size() const {
            return count;
        }

        DLLLOCAL bool empty() const {
            return !count;
        }

        DLLLOCAL const class_virt_pair_t& operator[](size_t i) const {
            assert(i < count);
            return data[i];
        }

    private:
        const class_virt_pair_t* data;
        size_t count;
    };

    DLLLOCAL BCSMList() {
    }

    DLLLOCAL BCSMList(const BCSMList &old);

    DLLLOCAL ~BCSMList();

    DLLLOCAL BCSMList& operator=(const BCSMList&) = delete;

    //! Returns a consistent snapshot of the list; safe to call while another thread changes the list
    DLLLOCAL View view() const {
        const Block* b = block.load(std::memory_order_acquire);
        if (!b) {
            return View(nullptr, 0);
        }
        return View(b->entries(), b->count.load(std::memory_order_acquire));
    }

    //! Returns the number of entries; see view()
    DLLLOCAL size_t size() const {
        return view().size();
    }

    DLLLOCAL void processMemberInitializationList(const QoreMemberMap& members, member_init_list_t& member_init_list);

    //! adds the class to the list if it is not in it
    /** @param cap if not nullptr, an error is recorded there instead of being raised, and no class is marked invalid
    */
    DLLLOCAL int add(QoreClass* thisclass, QoreClass* qc, bool is_virtual, AncestryErrorCapture* cap = nullptr);
    //! adds the classes of this list to the list of \a sc, or to \a target if not nullptr; see add()
    DLLLOCAL int addBaseClassesToSubclass(QoreClass* thisclass, QoreClass* sc, bool is_virtual,
            BCSMList* target = nullptr, AncestryErrorCapture* cap = nullptr);

    DLLLOCAL void alignBaseClassesInSubclass(QoreClass* thisclass, QoreClass* child, bool is_virtual);

    // returns 0 = can add, non-0 = cannot add
    DLLLOCAL void align(QoreClass* thisclass, QoreClass* qc, bool is_virtual);

    //! replaces the entries of the list with those of \a from, which is left empty (qore#7614)
    /** The new entries are published at once; the classes of the replaced entries, whose references the caller takes
        over, are added to \a released, to be released without the lock of the registry of ancestries
    */
    DLLLOCAL void replace(BCSMList& from, std::vector<QoreClass*>& released);

    //! marks the list as one that other threads can read: a block that is replaced is kept until the list is destroyed
    DLLLOCAL void setShared() {
        shared.store(true, std::memory_order_relaxed);
    }

    DLLLOCAL const QoreClass* getClass(qore_classid_t cid) const;
    //DLLLOCAL void execConstructors(QoreObject* o, BCEAList* bceal, ExceptionSink* xsink) const;
    DLLLOCAL void execDestructors(QoreObject* o, RuntimeConfig& rc, ExceptionSink* xsink) const;

    //! Runs the destructors of the base classes of an object with the budgets of its parts (qore#9751)
    /** Each class that has a destructor, or whose private data its default destructor releases, enters its part
        first (QoreObjectDestructorBudgets::enterPart())
    */
    DLLLOCAL void execDestructors(QoreObject* o, RuntimeConfig& rc, ExceptionSink* xsink,
            QoreObjectDestructorBudgets& budgets) const;
    DLLLOCAL void execSystemDestructors(QoreObject* o, RuntimeConfig& rc, ExceptionSink* xsink) const;
    //! Runs the copy methods of the base classes
    /** @return true if all of them ran to their end, also if the release of the last one's parameter raised an exception
        (see CopyMethodVariant::evalCopy())
    */
    DLLLOCAL bool execCopyMethods(QoreObject* self, QoreObject* old, RuntimeConfig& rc, ExceptionSink* xsink) const;
    DLLLOCAL bool execCopyMethods(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const;
    template <bool Lexical>
    DLLLOCAL bool execCopyMethodsImpl(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const;

    // parseResolve classes to the new class pointer after all namespaces and classes have been copied
    /** The classes of the replaced entries, whose references the caller takes over, are added to \a released
    */
    DLLLOCAL void resolveCopy(std::vector<QoreClass*>& released);

private:
    //! a block of entries: the count, then the entries
    struct Block {
        //! the number of published entries
        std::atomic<size_t> count{0};
        //! the number of entries that the block has room for
        size_t capacity;

        DLLLOCAL explicit Block(size_t capacity) : capacity(capacity) {
        }

        DLLLOCAL class_virt_pair_t* entries() {
            return reinterpret_cast<class_virt_pair_t*>(this + 1);
        }

        DLLLOCAL const class_virt_pair_t* entries() const {
            return reinterpret_cast<const class_virt_pair_t*>(this + 1);
        }

        //! allocates a block with room for \a capacity entries
        DLLLOCAL static Block* create(size_t capacity);
        //! frees a block (the entries have trivial destructors)
        DLLLOCAL static void destroy(Block* b);
    };
    static_assert(sizeof(Block) % alignof(class_virt_pair_t) == 0, "the entries follow the block header");
    static_assert(std::is_trivially_destructible<class_virt_pair_t>::value, "the entries are not destroyed");

    //! the published block; never changes in its published part while another thread can read it
    std::atomic<Block*> block{nullptr};
    //! the blocks replaced while another thread could read them; freed with the list
    std::vector<Block*> retired;
    //! true once other threads can read the list (see setShared()); written by the thread that builds the class and
    //! read by the thread that changes the list under the lock of the registry of ancestries
    std::atomic<bool> shared{false};

    // the classes in a long list by ID, so that adding a class does not scan the list: a class in a deep
    // hierarchy has all of its ancestors in its list, and each is added once to the list of each subclass (issue
    // #6106); only used from SML_INDEX_MIN entries, and rebuilt when it does not have an entry for each element (the
    // list is also built by the copy constructor, and classes keep their IDs when copied); only used by the thread
    // that changes the list
    std::unordered_map<qore_classid_t, const QoreClass*> id_index;

    static constexpr size_t SML_INDEX_MIN = 16;

    // returns true if the index is used for this list; makes it current first
    DLLLOCAL bool useIndex();

    // appends the class to the list and to the index if it is used
    DLLLOCAL void append(QoreClass* qc, bool is_virtual);

    //! publishes an entry at the end of the list
    DLLLOCAL void push(const class_virt_pair_t& e);

    //! publishes \a nb in place of the current block, which is kept or freed
    DLLLOCAL void publish(Block* nb);
};

// set of private class pointers; used when checking for recursive class inheritance lists
typedef vector_set_t<qore_class_private*> qcp_set_t;
//typedef std::set<qore_class_private*> qcp_set_t;

// BCNode
// base class pointer
class BCNode {
public:
    // populated automatically on creation
    const QoreProgramLocation* loc;
    NamedScope* cname = nullptr;
    char* cstr = nullptr;
    QoreParseTypeInfo* parsed_type = nullptr;
    const QoreTypeInfo* type_info = nullptr;
    QoreClass* sclass = nullptr;
    ClassAccess access;
    bool is_virtual : 1;
    bool parameterized_parent_registered : 1;
    //! the class was added with QoreClass::addBuiltinBaseClass(): its own ancestors are not in the list of ancestors
    //! of the subclass (qore#7614)
    bool parent_only : 1;
    //! the node references its class (see holdUnreferencedClass()), released with the node (qore#8504); not a
    //! bit-field: it is set by the thread that completes a parent class under the lock of the registry of ancestries
    //! (qore_class_private::rebuildAncestors()) while other threads read the other fields of the node, and by the
    //! thread that initializes the class, which can then be registered already.  The copy constructor reads it
    //! without that lock: it can change only while the ancestry of the copied class is not final, and a copy of such
    //! a class is always built again by qore_class_private::relinkCopiedAncestry(), whose rebuildAncestors() takes the
    //! reference for the nodes of the copy that need it
    std::atomic<bool> held_ref{false};
    //! the class of the node holds a reference to the constants of the parent class (qore_class_private::const_refs)
    //! for the Programs that share it; changed under the lock of the registry of ancestries, never copied; see
    //! qore_class_private::holdParentData()
    std::atomic<bool> holds_consts{false};
    //! as \a holds_consts, for the static variables of the parent class (qore_class_private::data_refs)
    std::atomic<bool> holds_data{false};

    DLLLOCAL BCNode(const QoreProgramLocation* loc, NamedScope* c, ClassAccess a) : loc(loc), cname(c), access(a),
            is_virtual(false), parameterized_parent_registered(false), parent_only(false) {
    }

    // this method takes ownership of *str
    DLLLOCAL BCNode(const QoreProgramLocation* loc, char* str, ClassAccess a) : loc(loc), cstr(str), access(a),
            is_virtual(false), parameterized_parent_registered(false), parent_only(false) {
    }

    // this method takes ownership of *type
    DLLLOCAL BCNode(const QoreProgramLocation* loc, QoreParseTypeInfo* type, ClassAccess a) : loc(loc),
            parsed_type(type), access(a), is_virtual(false), parameterized_parent_registered(false),
            parent_only(false) {
    }

    // for builtin base classes
    DLLLOCAL BCNode(const QoreProgramLocation* loc, QoreClass* qc, bool n_virtual = false) : loc(loc),
            access(Public), is_virtual(n_virtual), parameterized_parent_registered(false), parent_only(false) {
        setClassPointer(qc);
    }

    // for builtin base classes with explicit access level
    DLLLOCAL BCNode(const QoreProgramLocation* loc, QoreClass* qc, ClassAccess a, bool n_virtual = false)
            : loc(loc), access(a), is_virtual(n_virtual), parameterized_parent_registered(false),
            parent_only(false) {
        setClassPointer(qc);
    }

    // called at runtime with committed classes; a node that references its class references it in the copy too
    DLLLOCAL BCNode(const BCNode &old);

    DLLLOCAL ~BCNode();

    //! makes the node reference its class if the list of ancestors of \a cls, the class of the node, does not
    //! (qore#8504)
    /** The node otherwise relies on the reference of the list of ancestors, which keeps one class for each class ID:
        a class that inherits the import copy of a class and the class itself (or another copy of it), directly or
        through another parent class, has only one of them in its list, and the node of the other one would name a
        class that can be released first (its Program deleted), and that the list of ancestors of the class, built
        again from its nodes (qore_class_private::rebuildAncestors()), walks afterwards.  The node of a user class keeps
        naming its class: the signature of the class is made from the names of the classes of its nodes (do_sig(),
        made again by the AOT loader for each class with base classes), so a node repointed to a class of another
        name would make the signature of a class loaded from an AOT image differ from the one of the same class
        parsed, and the classes incompatible across Programs; the batch order of the AOT loader and
        QoreAOTBinaryDeserializer::rebuildBaseClassSmlOf() read the classes of the nodes too (the node of a builtin class
        names the class of its list instead; see qore_class_private::linkBaseClass())
    */
    DLLLOCAL void holdUnreferencedClass(const QoreClass* cls);

    //! repoints the node of a copied class to the copy of its class; the class that the node referenced is added to
    //! \a released (see BCList::resolveCopy())
    DLLLOCAL void resolveCopy(std::vector<QoreClass*>& released);

    //! Sets the base class pointer to the canonical (primary) pointer for the class
    /** BCNode holds an unreferenced pointer, therefore it must not store a wrapper for a class
        imported into a Program; such wrappers are reclaimed when the Program's class list is destroyed, while
        primary pointers are valid as long as the class's private data is valid (which is guaranteed here by the
        subclass's hierarchy reference on the base class)
    */
    DLLLOCAL void setClassPointer(QoreClass* qc);

    DLLLOCAL int tryResolveClass(QoreClass* cls, bool raise_error);

    DLLLOCAL ClassAccess getAccess() const { return access; }

    // returns -1 if a recursive reference is found, 0 if not
    DLLLOCAL int initializeHierarchy(QoreClass* cls, qcp_set_t& qcp_set);

    DLLLOCAL int initializeMembers(QoreClass* cls);

    // returns -1 if a recursive reference is found, 0 if not
    DLLLOCAL int initialize(QoreClass* cls);

    DLLLOCAL bool isBaseClass(QoreClass* qc, bool toplevel) const;

    DLLLOCAL const QoreMethod* runtimeFindCommittedMethod(const char* name, ClassAccess& n_access,
            const qore_class_private* class_ctx, bool allow_internal) const;
    DLLLOCAL const QoreMethod* runtimeFindCommittedStaticMethod(const char* name, ClassAccess& n_access,
            const qore_class_private* class_ctx, bool allow_internal) const;

    DLLLOCAL bool runtimeIsPrivateMember(const char* str, bool toplevel) const;

    DLLLOCAL void execConstructors(QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL void execConstructors(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL void execConstructorsImpl(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL const QoreMemberInfo* parseFindMember(const char* mem, const qore_class_private*& qc,
            ClassAccess& n_access, bool toplevel) const;
    DLLLOCAL const QoreVarInfo* parseFindVar(const char* name, const qore_class_private*& qc, ClassAccess& n_access,
            bool toplevel) const;

    DLLLOCAL const QoreClass* getClass(qore_classid_t cid, ClassAccess& n_access, bool toplevel) const;
    DLLLOCAL const QoreClass* getClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const;
    DLLLOCAL const QoreClass* parseGetClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const;
    //! as getClass(const qore_class_private&, ...), with the identity of the classes for private access
    //! (qore_class_private::sameClass(); qore#7036)
    DLLLOCAL const QoreClass* getAccessClass(const qore_class_private& qc, ClassAccess& n_access,
            bool toplevel) const;
    DLLLOCAL bool inHierarchy(const qore_class_private& qc, ClassAccess& n_access) const;
    DLLLOCAL bool inHierarchyStrict(const qore_class_private& qc, ClassAccess& n_access) const;
    //! as inHierarchy(), with the identity of the classes (qore_class_private::sameClass(); qore#7036)
    DLLLOCAL bool inAccessHierarchy(const qore_class_private& qc, ClassAccess& n_access) const;
    DLLLOCAL const ConstantEntry* findConstantEntry(const char* name) const;

    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindNormalMethod(const char* name, const qore_class_private* class_ctx,
            bool allow_internal) const;

    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindStaticMethod(const char* name, const qore_class_private* class_ctx,
            bool allow_internal) const;

    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseResolveSelfMethod(const QoreProgramLocation* loc, const char* name,
            const qore_class_private* class_ctx, bool allow_internal) const;

    DLLLOCAL bool parseCheckHierarchy(const QoreClass* cls, ClassAccess& n_access, bool toplevel) const;

    DLLLOCAL QoreVarInfo* parseFindStaticVar(const char* vname, const QoreClass*& qc, ClassAccess& n_access,
            bool check, bool toplevel) const;

    DLLLOCAL QoreValue parseFindConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool &found,
            const qore_class_private* class_ctx, bool allow_internal,
            const QoreProgramLocation* consumer_loc = nullptr) const;

    DLLLOCAL void initializeBuiltin();
};

typedef std::vector<BCNode*> bclist_t;

//  BCList
//  linked list of base classes, constructors called head->tail,
//  destructors called in reverse order (tail->head) (stored in BCSMList)
//  note that this data structure cannot be modified even if the class is
//  copied to a subprogram object and extended
//  this class is a QoreReferenceCounter so it won't be copied when the class is copied
//! The access of the ancestors of a class, computed once for the inheritance lists of several of its methods
//! (qore#7410)
/** It depends only on the hierarchy, not on the method; a caller that builds the lists of several methods of a class
    passes one to each of the walks, which computes it on the first one
*/
struct AncestorAccessCache {
    //! an ancestor of the class
    struct Entry {
        //! the class
        qore_class_private* cls;
        //! the access of its methods in the lists
        ClassAccess access;
        //! the classes whose code can call its methods through the lists if \a access is Internal
        owner_set_t owners;
    };

    //! true if the access has been computed
    bool valid = false;
    //! the ancestors in the order of the lists
    std::vector<Entry> entries;
    //! The remaining ancestors, in the immutable table below the chain of ordinary edges (qore#7439).
    const AncestorAccessCache* tail = nullptr;
    //! Owns the tail if it contains no merges and was only computed for this walk.
    std::unique_ptr<AncestorAccessCache> local_tail;
    //! Most restrictive access of the ordinary edges leading to that base.
    ClassAccess tail_access = Public;
};

class BCList : public bclist_t {
protected:
public:
    // special method (constructor, destructor, copy) list for superclasses
    BCSMList sml;
    bool valid = true;
    bool rescanned = false;
    // true if sml holds all ancestors of the class: set when the class has been initialized and each of its base
    // classes is a builtin class or a class whose own sml is complete; then the base classes do not have to be walked
    // again to add the ancestors to a subclass or to search the hierarchy (issue #6106)
    bool sml_complete = false;
    //! true if the hierarchy reaches each ancestor through one path only (no diamond); set with sml_complete
    /** Then the lookups of the hierarchy search it with the recursion through BCNode, which visits each class once
        here; otherwise (a diamond, or a hierarchy not known to be complete, such as that of a builtin class or of a
        class that is still being initialized) they search it with a walk that visits each class once (qore#6522).
        It does not change once set: the hierarchy of a class does not change after it has been initialized.
    */
    bool diamond_free = false;
    //! false if no class of the hierarchy inherits a parent class with private or private:internal access; set with
    //! sml_complete (true, conservatively, for a hierarchy not known to be complete; qore#6798)
    bool private_edge = true;

    //! Set after the parent classes have been resolved, if some edge of the hierarchy is private:internal.
    bool has_internal_inheritance = false;
    //! The immutable access table of a resolved class at a branch or internal edge, shared by classes that inherit its hierarchy (#7439).
    //! A copy of the base list builds its own table after its base class pointers have been resolved.
    mutable std::atomic<const AncestorAccessCache*> descendant_access{nullptr};

    DLLLOCAL BCList(BCNode* n) {
        push_back(n);
    }

    DLLLOCAL BCList() {
    }

    DLLLOCAL BCList(const BCList& old) : sml(old.sml), sml_complete(old.sml_complete),
            diamond_free(old.diamond_free), private_edge(old.private_edge),
            has_internal_inheritance(old.has_internal_inheritance) {
        assert(old.valid);
        reserve(old.size());
        // the destructor does not run if the constructor fails: the nodes copied are freed here (qore#7708)
        try {
            for (bclist_t::const_iterator i = old.begin(), e = old.end(); i != e; ++i) {
                QORE_CLASS_COPY_FAULT_POINT();
                push_back(new BCNode(*(*i)));
            }
        } catch (...) {
            for (BCNode* n : *this) {
                delete n;
            }
            clear();
            throw;
        }
    }

    DLLLOCAL ~BCList() {
        delete descendant_access.load(std::memory_order_relaxed);
        for (bclist_t::iterator i = begin(), e = end(); i != e; ++i)
            delete *i;
    }

    DLLLOCAL int initializeHierarchy(QoreClass* thisclass, qcp_set_t& qcp_set);

    DLLLOCAL int initializeMembers(QoreClass* thisclass);

    DLLLOCAL int initialize(QoreClass* thisclass);

    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseResolveSelfMethod(const QoreProgramLocation* loc, const char* name,
            const qore_class_private* class_ctx, bool allow_internal);

    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindNormalMethod(const char* name, const qore_class_private* class_ctx,
            bool allow_internal);
    // inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindStaticMethod(const char* name, const qore_class_private* class_ctx,
            bool allow_internal);

    DLLLOCAL const QoreMethod* runtimeFindCommittedMethod(const char* name, ClassAccess& access,
            const qore_class_private* class_ctx, bool allow_internal) const;
    DLLLOCAL const QoreMethod* runtimeFindCommittedStaticMethod(const char* name, ClassAccess& access,
            const qore_class_private* class_ctx, bool allow_internal) const;

    //! finds the first committed public method of the name (normal or static as \a is_static) in the parent classes
    //! reached through public inheritance only and not overridden by a private method: the method that a caller
    //! outside the class hierarchy can call (see qore_class_private::runtimeFindPublicCommittedMethod())
    DLLLOCAL const QoreMethod* runtimeFindPublicCommittedMethod(const char* name, bool is_static) const;

    //! finds the first committed method of the name (normal or static as \a is_static) in the parent classes that
    //! the class context \a class_ctx can call: the method that code of the class context calls (see
    //! qore_class_private::runtimeFindContextCallableCommittedMethod())
    DLLLOCAL const QoreMethod* runtimeFindContextCallableCommittedMethod(const char* name, ClassAccess& access,
            const qore_class_private* class_ctx, bool allow_internal, bool is_static) const;

    //! finds the first method of the name (normal or static as \a is_static) in the parent classes that the class
    //! context \a class_ctx can call at parse time (see qore_class_private::parseFindContextCallableMethod())
    DLLLOCAL const QoreMethod* parseFindContextCallableMethod(const char* name, const qore_class_private* class_ctx,
            bool allow_internal, bool is_static);

    DLLLOCAL bool match(const QoreClass* cls);
    DLLLOCAL void execConstructors(QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL void execConstructors(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void execConstructorsImpl(LexicalSemanticPolicy policy, QoreObject* o, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL bool runtimeIsPrivateMember(const char* str, bool toplevel) const;

    DLLLOCAL bool parseCheckHierarchy(const QoreClass* cls, ClassAccess& access, bool toplevel) const;

    DLLLOCAL const QoreMemberInfo* parseFindMember(const char* mem, const qore_class_private*& qc,
            ClassAccess& n_access, bool toplevel) const;

    DLLLOCAL const QoreVarInfo* parseFindVar(const char* vname, const qore_class_private*& qc, ClassAccess& access,
            bool toplevel) const;

    DLLLOCAL bool parseHasPublicMembersInHierarchy() const;

    DLLLOCAL const QoreClass* findInHierarchy(const qore_class_private& qc);

    //! searches the complete list of ancestors (sml) for the class (issue #6106)
    DLLLOCAL const QoreClass* findInSml(const qore_class_private& qc) const;

    DLLLOCAL const QoreClass* getClass(qore_classid_t cid, ClassAccess& n_access, bool toplevel) const;
    DLLLOCAL const QoreClass* getClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const;

    DLLLOCAL const QoreClass* parseGetClass(const qore_class_private& qc, ClassAccess& n_access, bool toplevel) const;
    //! as getClass(const qore_class_private&, ...), with the identity of the classes for private access
    //! (qore_class_private::sameClass(); qore#7036)
    DLLLOCAL const QoreClass* getAccessClass(const qore_class_private& qc, ClassAccess& n_access,
            bool toplevel) const;
    DLLLOCAL bool inHierarchy(const qore_class_private& qc, ClassAccess& n_access) const;
    DLLLOCAL bool inHierarchyStrict(const qore_class_private& qc, ClassAccess& n_access) const;
    //! as inHierarchy(), with the identity of the classes (qore_class_private::sameClass(); qore#7036)
    DLLLOCAL bool inAccessHierarchy(const qore_class_private& qc, ClassAccess& n_access) const;

    DLLLOCAL void addNewAncestors(QoreMethod* m);
    //! @param cache the access of the ancestors, computed once for the methods of a class (qore#7410)
    DLLLOCAL void addAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr);
    DLLLOCAL void addNewStaticAncestors(QoreMethod* m);
    DLLLOCAL void addStaticAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr);
    DLLLOCAL void parseAddAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr);
    DLLLOCAL void parseAddStaticAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr);

    //! Returns true if resolution changed method dispatch in this uncommitted hierarchy.
    DLLLOCAL bool parseResolveAbstract();

    DLLLOCAL QoreValue parseFindConstantValue(const char* cname, const QoreTypeInfo*& typeInfo, bool& found,
            const qore_class_private* class_ctx, bool allow_internal,
            const QoreProgramLocation* consumer_loc = nullptr) const;

    DLLLOCAL QoreVarInfo* parseFindStaticVar(const char* vname, const QoreClass*& qc, ClassAccess& access, bool check,
            bool toplevel) const;

    //! resolves the copies of the base classes; the classes of the replaced entries of the list of ancestors, whose
    //! references the caller takes over, are added to \a released (see BCSMList::resolveCopy())
    /** Only called for a class whose ancestry is final (see qore_class_private::checkResolveCopy())
    */
    DLLLOCAL void resolveCopy(std::vector<QoreClass*>& released);

    //! @param receiver the class whose abstract variant \a v is: the type arguments of its generic bases are
    //! substituted in \a v's signature (issue #5773)
    //! @param access the access of the variant returned in the method of the class that has it (qore#7277)
    //! a private:internal edge of a parent class is not followed: the class does not reach that class (qore#7316)
    //! @param implementer the class whose abstract variant is implemented: a private variant that it cannot use (one
    //! of a class that trusted code declared, for a class that sandboxed code declared; see
    //! qore_class_private::sandboxDeniesPrivateAccess()) does not implement it (qore#7651)
    DLLLOCAL MethodVariantBase* matchNonAbstractVariant(const std::string& name, MethodVariantBase* v,
            ClassAccess& access, const QoreTypeInfo* receiver = nullptr,
            const qore_class_private* implementer = nullptr) const;

    // runtime version for dynamically-created classes (e.g., JNI classes)
    DLLLOCAL MethodVariantBase* runtimeMatchNonAbstractVariant(const std::string& name, MethodVariantBase* v,
        bool relaxed_match, ClassAccess& access) const;

    DLLLOCAL bool isBaseClass(QoreClass* qc, bool toplevel) const;

    //! adds the classes of the hierarchy of \a thisparent, whose base classes these are, to the hierarchy of \a child
    /** Walks the hierarchy iteratively, as it can be as long as the code declares it (issue #6047); see
        qore_class_private::addBaseClassesToSubclass()
    */
    DLLLOCAL int addBaseClassesToSubclass(QoreClass* thisparent, QoreClass* child, bool is_virtual);

    //! as addBaseClassesToSubclass(), which locks the registry of ancestries if the list of ancestors of \a child
    //! can be appended to by another thread (see qore_class_private::lockAncestryIfLinked(), qore#7614); the caller
    //! holds the lock then
    /** @param target the list that the classes are added to, if not the list of ancestors of \a child
        @param cap if not nullptr, errors are recorded there; see BCSMList::add()
    */
    DLLLOCAL int addBaseClassesToSubclassIntern(QoreClass* thisparent, QoreClass* child, bool is_virtual,
            BCSMList* target = nullptr, AncestryErrorCapture* cap = nullptr);

    //! returns true if sml holds all ancestors of the class
    DLLLOCAL bool smlComplete() const {
        return sml_complete && valid;
    }

    //! sets sml_complete after the class has been initialized, if each base class's ancestor list is complete
    DLLLOCAL void setSmlComplete();

    DLLLOCAL void rescanParents(QoreClass* cls);

    DLLLOCAL void initializeBuiltin() {
        for (auto& i : *this) {
            (*i).initializeBuiltin();
        }
    }

    DLLLOCAL const ConstantEntry* findConstantEntry(const char* name) const;
};

// BCEANode
// base constructor evaluated argument node; created locally at run time
class BCEANode {
public:
   const QoreProgramLocation* loc = nullptr;
   QoreListNode* args = nullptr;
   const AbstractQoreFunctionVariant* variant = nullptr;
   bool execed = false;
   //! explicit base class constructor arguments (including an empty list) have already been recorded, by a base class
   //! argument list (qore#9076) or by a builtin constructor (QoreObject::execBaseClassConstructors(), qore#8874)
   bool args_set = false;
   //! for a class without a constructor: its base class constructors have been walked for the object (qore#6513)
   bool walked = false;
   //! the arguments were given by a builtin constructor (QoreObject::execBaseClassConstructors(), qore#8874): a base
   //! class argument list of a %Qore base class that gives the class arguments later is refused
   bool by_builtin = false;
   LexicalSemanticPolicy semantic_policy;

   DLLLOCAL BCEANode(const QoreProgramLocation* loc, QoreListNode* args, const AbstractQoreFunctionVariant* variant) : loc(loc), args(args), variant(reinterpret_cast<const MethodVariant*>(variant)), args_set(true) {
   }

   DLLLOCAL BCEANode(bool n_execed = true) : execed(n_execed) {
   }
};

/*
struct ltqc {
   bool operator()(const QoreClass* qc1, const QoreClass* qc2) const {
      return qc1 < qc2;
   }
};
*/

//typedef std::map<qore_classid_t, BCEANode*> bceamap_t;
typedef vector_map_t<qore_classid_t, BCEANode*> bceamap_t;

/*
  BCEAList
  base constructor evaluated argument list
*/
class BCEAList : public bceamap_t {
protected:
    DLLLOCAL ~BCEAList() {
        assert(empty());
    }

public:
    DLLLOCAL void deref(ExceptionSink* xsink);

    //! records that the base class constructors of a class without a constructor are walked for the object
    /** Only for a class that is reached through more than one path in a hierarchy (see
        qore_class_private::multi_path)

        @return true if they were already walked (qore#6513)
    */
    DLLLOCAL bool visitNoConstructorClass(qore_classid_t classid);

    //! returns true if the class has been constructed for the object, or is given arguments for its constructor
    //! (by the base class argument list of a constructor or by a builtin constructor, qore#8874)
    DLLLOCAL bool isConstructedOrGiven(qore_classid_t classid) const;

    //! saves the arguments of the constructor of a class given by a base class argument list
    /** @return 0 for success (also if the class has been constructed: the arguments are ignored), -1 if an exception
        was raised, 1 if a builtin constructor has given the class arguments (QoreObject::execBaseClassConstructors(),
        qore#8874; also if the class has been constructed with them since): the arguments are not saved and no
        exception is raised, the caller raises it
    */
    DLLLOCAL int add(qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink);
    DLLLOCAL int add(LexicalSemanticPolicy policy, qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink);
    template <bool Lexical>
    DLLLOCAL int addImpl(LexicalSemanticPolicy policy, qore_classid_t classid, const QoreListNode* arg, const AbstractQoreFunctionVariant* variant, const QoreProgramLocation* loc, ExceptionSink* xsink);
    //! saves the arguments of the constructor of a class given by a builtin constructor (qore#8874)
    /** The caller has checked that the class has not been constructed for the object or given arguments

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int addFromBuiltinConstructor(qore_classid_t classid, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreListNode* findArgs(qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc);
    DLLLOCAL QoreListNode* findArgs(LexicalSemanticPolicy& policy, qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc);
    template <bool Lexical>
    DLLLOCAL QoreListNode* findArgsImpl(LexicalSemanticPolicy& policy, qore_classid_t classid, bool* aexeced, const AbstractQoreFunctionVariant*& variant, const QoreProgramLocation*& loc);
};

//! The construction of an object by a builtin constructor of a class that runs the constructors of its base classes
//! itself (QoreClass::setConstructorRunsBaseClassConstructors(), qore#8874)
/** A frame of a stack of the thread, for the call of the constructor: QoreObject::execBaseClassConstructors() checks
    that the innermost frame of the thread is for its object (the construction of another object that the constructor
    runs before the call has removed its frame by then) and runs the constructors of the base classes with the list of
    the construction, as the constructor's prelude does for other classes
    (ConstructorMethodVariant::constructorPreludeImpl()); the frame is removed when the call of the constructor ends,
    also with an exception
*/
class QoreBaseClassConstructionFrame {
public:
    DLLLOCAL QoreBaseClassConstructionFrame(QoreObject* self, const QoreClass& cls, BCList* bcl, BCEAList* bceal,
            RuntimeConfig& rc, bool lexical) : self(self), cls(cls), bcl(bcl), bceal(bceal), rc(rc), lexical(lexical),
            prev(current) {
        // the argument list exists for every class with base classes
        assert(!bcl || bceal);
        current = this;
    }

    DLLLOCAL ~QoreBaseClassConstructionFrame() {
        assert(current == this);
        current = prev;
    }

    //! returns true if the constructors of the base classes were run (or their run was started) for the frame
    DLLLOCAL bool done() const {
        return ran;
    }

    //! returns true if the call that runs the constructors of the base classes succeeded for the frame
    DLLLOCAL bool succeeded() const {
        return ok;
    }

    //! runs the constructors of the base classes of the object of the innermost frame of the thread for \a self
    /** @see QoreObject::execBaseClassConstructors()
    */
    DLLLOCAL static int exec(QoreObject* self, const QoreClass* base, const QoreListNode* args, ExceptionSink* xsink);

    DLLLOCAL QoreBaseClassConstructionFrame(const QoreBaseClassConstructionFrame&) = delete;
    DLLLOCAL QoreBaseClassConstructionFrame& operator=(const QoreBaseClassConstructionFrame&) = delete;

private:
    QoreObject* self;
    //! the class whose builtin constructor is running
    const QoreClass& cls;
    //! the base classes of the class (nullptr if it has none)
    BCList* bcl;
    //! the arguments of the base class constructors of the object (shared by every constructor of the object;
    //! nullptr if the class has no base classes)
    BCEAList* bceal;
    RuntimeConfig& rc;
    //! the constructor runs with a lexical semantic policy
    bool lexical;
    //! the constructors of the base classes were run (or their run was started)
    bool ran = false;
    //! the call that runs the constructors of the base classes succeeded (all of them ran)
    bool ok = false;
    QoreBaseClassConstructionFrame* prev;

    //! the innermost frame of the thread
    DLLLOCAL static thread_local QoreBaseClassConstructionFrame* current;
};

//! instantiates self for the initializers of the members of an object
struct SelfInstantiatorHelper {
    LocalVar* selfid;
    //! if self cannot be instantiated, MEMORY-ALLOCATION-ERROR is raised in \a xsink, and the helper is false
    //! (qore#8470)
    DLLLOCAL SelfInstantiatorHelper(LocalVar* n_selfid, QoreObject* self, ExceptionSink* xsink)
            : selfid(n_selfid->instantiateSelf(self, xsink) ? nullptr : n_selfid) {
    }
    DLLLOCAL ~SelfInstantiatorHelper() {
        if (selfid) {
            selfid->uninstantiateSelf();
        }
    }
    //! returns false if self could not be instantiated
    DLLLOCAL explicit operator bool() const {
        return selfid;
    }
};

// signature hash size - we use SHA1 for performance reasons (and because we don't necessarily need the best cryptographic security)
#define SH_SIZE 20

// class "signature" hash for comparing classes with the same name from different program objects at runtime
class SignatureHash {
protected:
    unsigned char buf[SH_SIZE];
    bool is_set;
#ifdef DEBUG
    //! the strings hashed by update() in order, for the dbg_class_signature() debug hook only
    /** The hash is the XOR of the SHA1 digests of these strings; an AOT-loaded hash (setRawHash()) has none
        (examples/test/qore/classes/class-signature-golden.qtest)
    */
    std::vector<std::string> dbg_parts;
#endif

    DLLLOCAL void set(const QoreString& str);

    DLLLOCAL void clearHash() {
        memset(buf, 0, SH_SIZE);
    }

    DLLLOCAL void copyHash(const SignatureHash& other) {
        memcpy(buf, other.buf, SH_SIZE);
    }

public:
    DLLLOCAL SignatureHash() : is_set(false) {
        clearHash();
    }

    DLLLOCAL SignatureHash(const SignatureHash& old) : is_set(old.is_set) {
        if (is_set)
            copyHash(old);
#ifdef DEBUG
        dbg_parts = old.dbg_parts;
#endif
    }

    DLLLOCAL void update(const QoreString& str);

    DLLLOCAL void updateEmpty() {
        assert(!is_set);
        clearHash();
        is_set = true;
    }

    DLLLOCAL bool operator==(const SignatureHash& other) const {
        // if either one of the hashes is not set, then the comparison always fails
        if (!is_set || !other.is_set)
            return false;
        return !memcmp(buf, other.buf, SH_SIZE);
    }

    DLLLOCAL SignatureHash& operator=(const SignatureHash& other) {
        if (!other.is_set) {
            assert(false);
            clear();
        } else {
            if (!is_set)
                is_set = true;
            copyHash(other);
#ifdef DEBUG
            dbg_parts = other.dbg_parts;
#endif
        }
        return *this;
    }

    DLLLOCAL operator bool() const {
        return is_set;
    }

    // appends the hash to the string
    DLLLOCAL void toString(QoreString& str) const {
        for (unsigned i = 0; i < SH_SIZE; ++i) {
            str.sprintf("%02x", buf[i]);
        }
    }

#ifdef DEBUG
    // for debugging only; uses a static buffer
    DLLLOCAL const char* debugToString() const {
        // never destroyed: code run at exit can still call it (qore#8450)
        static QoreNeverDestroyedLocal<QoreString> str_storage;
        QoreString& str = str_storage.get();
        str.clear();
        for (unsigned i = 0; i < SH_SIZE; ++i) {
            str.sprintf("%02x", buf[i]);
        }
        return str.c_str();
    }

    //! returns the strings hashed by update() in order (for the dbg_class_signature() debug hook)
    DLLLOCAL const std::vector<std::string>& dbgGetParts() const {
        return dbg_parts;
    }
#endif

    DLLLOCAL char* getHash() const {
        assert(is_set);
        return (char*)buf;
    }

    DLLLOCAL void setRawHash(const void* data) {
        memcpy(buf, data, SH_SIZE);
        is_set = true;
#ifdef DEBUG
        dbg_parts.clear();
#endif
    }

    DLLLOCAL void clear() {
        if (is_set) {
            is_set = false;
            clearHash();
        }
#ifdef DEBUG
        dbg_parts.clear();
#endif
    }
};

#define QCCM_NORMAL (1 << 0)
#define QCCM_STATIC (1 << 1)

// QoreClass pointers associated with a qore_class_private object and their pointer reference counts
typedef vector_map_t<QoreClass*, unsigned> qc_ref_map_t;

// private QoreClass implementation
// only dynamically allocated; reference counter managed in "refs"
//! Returns true if the calling thread deletes the Program's data (see qore_program_private::waitForTerminationAndClear())
/** Only the address is compared: the Program is not dereferenced
*/
DLLLOCAL bool qore_program_torn_down_by_current_thread(const QoreProgram* pgm);

//! Returns the Program with the ID \a id if the calling thread is deleting its data, otherwise nullptr
DLLLOCAL QoreProgram* qore_get_program_torn_down_by_current_thread(qore_program_id_t id);

//! see qore_thread_intern.h
DLLLOCAL bool qore_program_has_module_lifetime(const QoreProgram* pgm);
//! see qore_thread_intern.h
DLLLOCAL bool qore_module_lifetime_active();

//! Returns a new number for qore_class_private::allocation_id (never 0)
DLLLOCAL uint64_t qore_class_next_allocation_id();

//! One lock of the class data per cache line, so that classes hashed to different locks do not share one
struct alignas(64) QoreClassDataLock {
    std::mutex m;
};

//! the number of the class data locks (see qore_class_private::dataLock())
constexpr size_t QoreClassDataLockCount = 64;

//! the class data locks, which the classes share by address; leaf locks registered with the fork handlers (qore#6732)
DLLLOCAL extern QoreClassDataLock (&qore_class_data_locks)[QoreClassDataLockCount];

//! Returns the class data lock of the private data of a class at the given address
DLLLOCAL inline std::mutex& qore_class_data_lock(const void* p) {
    // the low bits only reflect the allocation granularity
    return qore_class_data_locks[(reinterpret_cast<uintptr_t>(p) >> 6) % QoreClassDataLockCount].m;
}

//! True if the class's own call of the constructor of its base class (its base class constructor initializer) may
//! select a private constructor of a class that trusted code declared in a class that sandboxed code declared
/** False: such a constructor is \c private:internal for the class as every other private declaration of the trusted
    class is; the variant search selects the constructor that it selects for any subclass, and a private one is
    refused with a parse error that tells the host to give the trusted class a constructor that is not private
    (qore_class_private::parseCheckSandboxBaseConstructor(); qore#6843)
*/
constexpr bool QoreSandboxBaseInitializerPrivateCtor = false;

//! The private variants of a class that trusted code declared that a variant search may select in a class context
//! that sandboxed code declared (qore#6843)
/** Only the call of the base class's version of a method by its override can select such a variant, and only the
    variant that the override overrides, on its own object (with QoreSandboxBaseInitializerPrivateCtor, also the
    class's own call of the constructor of its base class, which may then select any constructor of the base class, as
    it constructs its own object).  The setting is made for the variant search of such a call only: not for the parse
    or the evaluation of its arguments, nor for the code that the call runs.
*/
struct QoreSandboxSuperCall {
    //! the one variant of the base class's method that the override overrides
    const AbstractQoreFunctionVariant* variant = nullptr;
    //! the constructor of the base class whose variants the class's own base class constructor call may select
    const QoreMethod* constructor = nullptr;
    //! at run time: the object of the call, which must be the object of the override
    const QoreObject* self = nullptr;
};

//! The private variants that the variant search of a call being parsed may select (see QoreSandboxSuperCall)
struct QoreSandboxSuperCallPending {
    //! the call node whose variant search may select them
    const void* node = nullptr;
    //! the private variants that it may select
    QoreSandboxSuperCall sc;
};

//! Keeps the namespace of a class from being destroyed while it is used (qore_class_private::enterNamespace(),
//! qore#8155); see QoreNamespaceIntern.h
class QoreNamespaceEntry;

//! Sentinel passed as fallback_ctx to getMethodForEval()/evalMethodFallback()/evalMethodGivenArgs() meaning
//! "derive the hidden-base fallback caller from class_ctx or runtime_get_class_if_any()"
DLLLOCAL inline const qore_class_private* qore_fallback_current_class() {
    return reinterpret_cast<const qore_class_private*>(static_cast<uintptr_t>(1));
}

//! Tags \a ctx as a public-only hidden-base fallback caller (used by call_object_method() / call_object_method_args(),
//! which refuse private overrides with METHOD-IS-PRIVATE, #9773)
DLLLOCAL inline const qore_class_private* qore_fallback_public_only(const qore_class_private* ctx) {
    return ctx ? reinterpret_cast<const qore_class_private*>(reinterpret_cast<uintptr_t>(ctx) | static_cast<uintptr_t>(1))
        : nullptr;
}

class qore_class_private {
    template <class> friend class QoreTypeOwnerOf;
public:
    template <bool Lexical, typename... Args>
    DLLLOCAL QoreValue evalMethodWithPolicy(LexicalSemanticPolicy policy, Args&&... args) const {
        if constexpr (Lexical) {
            return evalMethod(policy, std::forward<Args>(args)...);
        } else {
            return evalMethod(std::forward<Args>(args)...);
        }
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL QoreValue evalPseudoMethodWithPolicy(LexicalSemanticPolicy policy, Args&&... args) const {
        if constexpr (Lexical) {
            return evalPseudoMethod(policy, std::forward<Args>(args)...);
        } else {
            return evalPseudoMethod(std::forward<Args>(args)...);
        }
    }


    const QoreProgramLocation* loc; // location of declaration
    std::string name;               // the name of the class
    std::string path;               // the full namespace path for the class
    QoreClass* cls = nullptr;       // parent class
private:
    //! parent namespace: the namespace that declared the class; cleared by namespaceDeleted() when that namespace is
    //! destroyed
    /** A class can outlive its namespace: the namespace tree is destroyed with the owning
        Program's data (qore_program_private::del()), while an object of the class keeps only a
        dependency reference to the Program, so the class itself stays alive afterwards.  The copies of the class share
        this private data, so threads in other Programs read the pointer while the namespace is destroyed: it is
        written under dataLock() (setNamespace(), namespaceDeleted()) and read with one acquire load.  At run time it
        is dereferenced only through enterNamespace(), which keeps the namespace from being destroyed while it is used,
        and getNamespaceProgram() returns the Program that owns it without dereferencing it; getDeclaringNamespace()
        is for the code that keeps the namespace alive itself, such as the parser (qore#8155).  It is private, so that
        code outside the class cannot read it without these accessors; declared here, so that the layout of the
        class is unchanged.
    */
    std::atomic<qore_ns_private*> decl_ns{nullptr};
    //! stored namespace path (without leading "::") kept after decl_ns is cleared; guarded by dataLock() (qore#8784)
    std::string decl_ns_path;
    //! true once decl_ns_path and decl_ns_visible have been recorded from a namespace; guarded by dataLock() (qore#8784)
    bool has_decl_ns_info = false;
    //! true if the declaring namespace and all its ancestors are exported; guarded by dataLock() (qore#8784)
    bool decl_ns_visible = true;
public:
    BCList* scl = nullptr;          // base class list
    //! whether a base class of the class, at any level, is a builtin class: -1 not known yet, 0 no, 1 yes; known once
    //! the class is committed, when its hierarchy no longer changes (see hasBuiltinAncestor(); qore#7039)
    mutable std::atomic<signed char> builtin_ancestor_state{-1};
    //! whether a base class has the code of another Program (see spansPrograms()): 0 if not known yet, 1 if not, 2 if
    //! so; the hierarchy does not change once objects of the class exist
    mutable std::atomic<signed char> spans_programs_cache{0};
    //! true if the class is the copy of a class of another namespace (a builtin class, a module's class, a class
    //! that a Program imports), which outlives the Program the copy is in; see ownedByProgram()
    bool ns_copy = false;
    //! false when an AOT class was reconstructed without proof that its loading Program declared it
    bool declaration_owner_known = true;
    //! true if the class was declared with PO_ALLOW_BARE_REFS, so that a member is reached by its unscoped name in
    //! the class (issue #3286)
    bool parse_abr = false;
    //! true if the class was declared with %broken-gate-inheritance: it does not inherit the user-defined gates of its
    //! parent classes (qore#9375)
    bool broken_gate_inheritance = false;
    qc_ref_map_t qcrefs;            // QoreClass pointers associated with this private object (besides cls); guarded by
                                    // dataLock()

    //! the gate of the synchronized static methods of the class
    /** Like the other locks of objects that code holds while it runs (see design/fork-handlers.md), it is not covered
        by the fork handlers: a child created with fork() while another thread runs a synchronized static method of the
        class cannot call one.  The short sections of the class data use dataLock() instead, which is covered.
    */
    mutable VRMutex gate;

    hm_method_t hm,                 // "normal" (non-static) method map
        shm;                        // static method map

    AbstractMethodMap ahm;          // holds abstract variants with no implementation in the current class

    ConstantList constlist;         // class constants

    // member list (map)
    QoreMemberMap members;
    //! the class's own member initialization list (in hierarchy initialization order), built before the class is
    //! published
    MemberInitGen member_init;
    //! the member initialization list that objects use: member_init, or the newest one built again
    //! (rebuildBuiltinMembers(), qore#7701); read with acquire
    std::atomic<const MemberInitGen*> member_init_cur{&member_init};
    //! the member initialization lists built again (the newest last); kept for the objects that are being initialized
    //! with them
    std::vector<std::unique_ptr<MemberInitGen>> member_init_gens;

    // static var list (map)
    QoreVarMap vars;

    const QoreMethod* system_constructor = nullptr,
        * constructor = nullptr,
        * destructor = nullptr,
        * copyMethod = nullptr,
        * methodGate = nullptr,
        * memberGate = nullptr,
        * memberNotification = nullptr;

    //! the user-defined gates that the subclasses of the class inherit from its parent classes, by QoreGateKind
    /** The gate of the first parent class in declaration order that has one for its subclasses (getInheritableGate()),
        reached through a parent class that the class does not inherit with private:internal; set with the gates
        that the class inherits itself (qore#9375)
    */
    const QoreMethod* parent_gates[QGK_NUM] = {nullptr, nullptr, nullptr};

    q_member_write_gate_t member_write_gate = nullptr;
    qore_classid_t member_write_gate_classid = 0;

    //! the check of the external builtin variants of the class with QCF_CONDITIONAL_ACCESS (qore#8285)
    /** see QoreClass::setVariantCallableCheck(); atomic, as a module can register it while searches run
    */
    std::atomic<q_external_variant_callable_t> variant_callable_check{nullptr};
    //! the check of the variants with QCF_CONDITIONAL_ACCESS that gets the object of the call (qore#8566)
    /** see QoreClass::setVariantCallableObjectCheck(); preferred to variant_callable_check when set
    */
    std::atomic<q_external_variant_callable_object_t> variant_callable_object_check{nullptr};

    //! set when the class declares or inherits a member whose value is held in external storage
    /** see QoreClass::addBuiltinMemberWithAccessors(); set before the class is published, so that member access
        only looks for the accessors of such classes; also set after it is published, when its members are built again
        with the members of later ancestors (qore#7701), before the new members are published and before the data of
        the class are marked final: member access uses mayHaveMemberAccessors(), which reads it with the finality of
        the data in member_accessor_check; set with setHasMemberAccessors()
    */
    std::atomic<bool> has_member_accessors{false};
    //! the state that mayHaveMemberAccessors() reads with one load (qore#7701): MAC_HAS (has_member_accessors) and
    //! MAC_NOT_FINAL (the data of the class are not final: !data_final); 0 for a class that has no member held in
    //! external storage and whose members are final, every user class among them
    /** Written with atomic read-modify-write operations only (setHasMemberAccessors(), setDataFinal()), so that the
        two flags, which different threads can set, are never lost; MAC_NOT_FINAL is cleared with a release store after
        the new members of the class are published and data_final is set, so that a reader that loads 0 (acquire) sees
        the final members
    */
    std::atomic<uint8_t> member_accessor_check{0};
    //! set in member_accessor_check when the class declares or inherits a member held in external storage
    static constexpr uint8_t MAC_HAS = 1;
    //! set in member_accessor_check while the data of the class are not final
    static constexpr uint8_t MAC_NOT_FINAL = 2;
    //! Set when code in other threads can reach the class (issue #6422)
    /** A builtin class committed into a namespace (QoreNamespace::addSystemClass()) outside a module's
        initialization, a builtin class committed during a module's initialization once the initialization has
        returned, and a user class when it is committed.  From then on other threads can read the class's members and
        flags without a lock, so a module can no longer add a member through the API (QoreClass::addMember(),
        QoreClass::addBuiltinMemberWithAccessors()); only the API's additions read it, under the lock that also
        serializes its setting.
    */
    std::atomic<bool> reachable{false};
    //! the cached result of runtimeAllMembersPublic(): -1 if not determined yet, otherwise 0 or 1; beside the flag above,
    //! in its padding, so that the size of the class's data does not change (#7048)
    mutable std::atomic<int8_t> runtime_all_members_public{-1};
    //! Set when code in other threads can look up and call the methods of the class through a subclass (qore#7702)
    /** Set for the ancestors of a class when it is published (markReachable()), for a base class and its ancestors
        when the base class is added to a class whose methods are shared (markBaseClassShared()), and for a class
        whose methods are shared (methodsShared(): the class or one of its registered subclasses is reachable) and for
        its ancestors when the links of the registry to its subclasses are dropped because its data are complete
        (DataRegistry::complete()): a published subclass is no longer found in the registry then.  The ancestors of a
        class that is marked are marked with it (markAncestorsShared()), or when they are added to it later.

        Written only when not set, with the lock of the registry of the data held; read with it (methodsShared()), and
        without it by the check of markBaseClassShared() before it takes the lock (qore#7703).  In the padding after
        the flags above, so that the size of the class's data does not change
    */
    std::atomic<bool> subclass_shared{false};
    //! the cache of runtimeGetContextStorageMembers(): a chain of nodes, one for each class context; nodes are only added
    //! and are deleted with the class (#7180)
    mutable std::atomic<struct ContextStorageNode*> context_storage_head{nullptr};
    //! the cache of the method that code of a class context calls in place of a method found by a run-time lookup in
    //! this class (the object's class) in a hierarchy with a diamond (see runtime_find_context_override()): a chain of
    //! nodes, one for each class context and method found; nodes are only added, and are deleted with the methods of
    //! the class (qore#6798)
    mutable std::atomic<struct ContextOverrideNode*> context_override_head{nullptr};

    DLLLOCAL QoreValue evalMemberWriteGate(QoreObject* self, const char* member, QoreValue value,
        QoreMemberWriteOp operation, ExceptionSink* xsink) const;

    //! returns true if the class can have a member whose value is held in external storage
    /** False only if the class has none and its members are final (qore#7701): the members of a class whose data are
        not final can be built again with members of later ancestors that have accessors, which are published after
        the flag is set, so a class whose data are not final is checked member by member.  Both are read with one
        acquire load of member_accessor_check, whose MAC_NOT_FINAL flag is cleared after the new members are
        published, so that a class seen without flags is seen with its final members
    */
    DLLLOCAL bool mayHaveMemberAccessors() const {
        // one load, as the check of has_member_accessors alone was (see member_accessor_check)
        return member_accessor_check.load(std::memory_order_acquire) != 0;
    }

#ifdef DEBUG
    //! debug builds: returns an empty string if member_accessor_check agrees with has_member_accessors and data_final,
    //! else the disagreement (qore#7701)
    /** @param check_has false to check only MAC_NOT_FINAL, where a module can add a member with accessors to the
        class in another thread meanwhile (setHasMemberAccessors() sets the flag and then the bit)
    */
    DLLLOCAL std::string dbgCheckAccessorState(bool check_has = true) const {
        uint8_t s = member_accessor_check.load(std::memory_order_acquire);
        if (check_has && static_cast<bool>(s & MAC_HAS) != has_member_accessors.load(std::memory_order_acquire)) {
            return std::string("MAC_HAS is ") + ((s & MAC_HAS) ? "set" : "not set") + " but has_member_accessors is "
                + (has_member_accessors.load(std::memory_order_acquire) ? "true" : "false");
        }
        if (static_cast<bool>(s & MAC_NOT_FINAL) == data_final.load(std::memory_order_acquire)) {
            return std::string("MAC_NOT_FINAL is ") + ((s & MAC_NOT_FINAL) ? "set" : "not set")
                + " but data_final is " + (data_final.load(std::memory_order_acquire) ? "true" : "false");
        }
        return "";
    }
#endif

    //! marks the class as declaring or inheriting a member whose value is held in external storage
    /** Written only when it changes: a member added to a published class (module-jni) is added while other threads
        read the class's flags without a lock
    */
    DLLLOCAL void setHasMemberAccessors() {
        if (!has_member_accessors.load(std::memory_order_relaxed)) {
            has_member_accessors.store(true, std::memory_order_relaxed);
        }
        if (!(member_accessor_check.load(std::memory_order_relaxed) & MAC_HAS)) {
            member_accessor_check.fetch_or(MAC_HAS, std::memory_order_release);
        }
    }

    //! sets data_final and the MAC_NOT_FINAL flag of member_accessor_check accordingly (qore#7701)
    /** The two are written one after the other: the writers are serialized, as for data_final itself.  Before the
        class is published (openBuiltinAncestry(), closeAncestry() for the pseudo-classes, the import copy
        constructor) only the thread that makes the class writes them; once it is published, only the registry of the
        data does (DataRegistry::link() and DataRegistry::complete()), with its lock held.  A reader that sees one
        written and not the other yet takes the accessor path for a class that may not need it, which is only slower.

        @param is_final true if the data of the class are final
        @param order the memory order of the store of data_final (release, or relaxed before the class is published)
    */
    DLLLOCAL void setDataFinal(bool is_final, std::memory_order order = std::memory_order_release) {
        if (is_final) {
            data_final.store(true, order);
            member_accessor_check.fetch_and(static_cast<uint8_t>(~MAC_NOT_FINAL), order);
        } else {
            // set first: a reader that sees data_final false must also take the accessor path
            member_accessor_check.fetch_or(MAC_NOT_FINAL, order);
            data_final.store(false, order);
        }
    }

    //! returns the class that registered the member write gate of the class: the class or one of its base classes
    /** @return the class, or nullptr if it is not found (never expected)
    */
    DLLLOCAL const qore_class_private* getMemberWriteGateClass() const;

    //! refuses the builtin code of \a code_cls that serves a member access as a builtin method call is refused
    /** The isolation of the tenants of a trusted build for the provenance of the object (applied by \a provenance)
        and the functional domains of \a code_cls (see qore_check_builtin_member_code_domain(); qore#8026)

        @param code_cls the class that declares the accessors or registered the write gate
        @param provenance the object's provenance, applied for the access
        @param mem the name of the member
        @param xsink for the exception of a refused access

        @return 0 if the access may proceed, -1 if it is refused (an exception was raised)
    */
    DLLLOCAL static int checkExternalMemberCode(const qore_class_private& code_cls,
            const QoreSandboxProvenanceHelper& provenance, const char* mem, ExceptionSink* xsink);

    //! returns the declaration of a member whose value is held in external storage, or nullptr
    DLLLOCAL const QoreMemberInfo* findAccessorMember(const char* mem) const {
        if (!mayHaveMemberAccessors()) {
            return nullptr;
        }
        const QoreMemberInfo* mi = members.find(mem);
        return mi && mi->getAccessors() ? mi : nullptr;
    }

    //! as findAccessorMember() for the member name \a mem of \a len bytes
    DLLLOCAL const QoreMemberInfo* findAccessorMember(const char* mem, size_t len) const {
        if (!mayHaveMemberAccessors()) {
            return nullptr;
        }
        const QoreMemberInfo* mi = members.find(mem, len);
        return mi && mi->getAccessors() ? mi : nullptr;
    }

    //! returns true if the member is held outside the object: an undeclared member of a class with a write gate, or
    //! a declared member with accessors
    DLLLOCAL bool isExternalMemberForWrite(const char* mem) const {
        if (member_write_gate && !members.find(mem)) {
            return true;
        }
        return findAccessorMember(mem) != nullptr;
    }

    //! marks the class as reachable by code in other threads (issue #6422)
    /** Marked under the lock of the registry of the data (qore#7702): a completion of the class that found it not
        reachable, and so changes its methods, is done before the class is reachable (completeBuiltinData())
    */
    DLLLOCAL void markReachable();

    //! records that code in other threads can look up and call the methods of the ancestors of the class
    //! (subclass_shared), as the class is reachable or a published subclass reaches it; the lock of the registry of the
    //! data is held (qore#7702)
    /** Walks the lists of base classes, as the list of ancestors of the class does not have the base classes added
        to a parent class whose ancestry is not final yet, nor the ancestors of a parent class added with
        QoreClass::addBuiltinBaseClass(); the lock of the registry of ancestries is taken when the walk reaches a
        class whose ancestry is not final.  A worklist; with markBaseClassesShared() if it cannot grow.
    */
    DLLLOCAL void markAncestorsShared() noexcept;

    //! marks the classes of the list of base classes of the class that are not marked and, recursively, those of
    //! their own lists (subclass_shared), but \a root; the lock of the registry of the data is held, and \a al holds
    //! that of the registry of ancestries, or takes it when the walk reaches a class whose ancestry is not final
    //! (qore#7702); used by markAncestorsShared() when its worklist cannot grow
    DLLLOCAL void markBaseClassesShared(const qore_class_private& root, std::unique_lock<std::mutex>& al) noexcept;

    //! sets subclass_shared if it is not set; the lock of the registry of the data is held (qore#7702)
    DLLLOCAL void setSubclassShared() noexcept;

    //! records that code in other threads can look up and call the methods of \a base and of its ancestors
    //! (subclass_shared) if they can do so for this class (methodsShared()), after \a base was added to its base
    //! classes (qore#7702)
    /** A base class added to a class whose base classes are not all added, after a subclass of the class was
        published, is not among the ancestors that markReachable() marked for the subclass, and is not registered with
        the class in the registry of the data until the class is finalized: it is marked here, so that its resolution
        when it is registered, or a later one, is staged as well.  Takes the lock of the registry of the data, after
        the lock of the registry of ancestries is released; the base classes added to \a base later are marked when
        they are added, as \a base is then shared.  Called by BaseClassSharedMark, also when the addition fails: a
        class marked that is not reached is only resolved in stages.
    */
    DLLLOCAL void markBaseClassShared(qore_class_private& base) noexcept;

    //! calls markBaseClassShared() when it is destroyed: made before a base class is added to a builtin class, so
    //! that the base class is marked also if the addition fails after the base class was added to the list of base
    //! classes (qore#7702)
    class BaseClassSharedMark {
    public:
        DLLLOCAL BaseClassSharedMark(qore_class_private& qc, qore_class_private& base) : qc(qc), base(base) {
        }

        DLLLOCAL ~BaseClassSharedMark() {
            qc.markBaseClassShared(base);
        }

        BaseClassSharedMark(const BaseClassSharedMark&) = delete;
        BaseClassSharedMark& operator=(const BaseClassSharedMark&) = delete;

    private:
        qore_class_private& qc;
        qore_class_private& base;
    };

    //! called when a builtin class is committed into a namespace: marks it reachable now, or when the module whose
    //! initialization is running returns from it (issue #6422)
    DLLLOCAL void systemClassCommitted();

    //! returns true if code in other threads can reach the class
    DLLLOCAL bool isReachable() const {
        return reachable.load(std::memory_order_acquire);
    }

    //! adds a member through the API, unless the class is reachable; returns -1 with CLASS-MEMBER-ADD-ERROR then
    /** \a add makes the addition, under the lock that serializes the marking (issue #6422)
    */
    DLLLOCAL int addMemberApi(const char* mem, ExceptionSink* xsink, const std::function<void()>& add);

    //! adds a declared member whose value is held in external storage; see QoreClass::addBuiltinMemberWithAccessors()
    DLLLOCAL void addBuiltinMemberWithAccessors(const char* mem, ClassAccess access, const QoreTypeInfo* n_typeinfo,
            q_member_get_t get, q_member_set_t set, const void* ptr, q_member_del_t del);

    //! reads a declared member whose value is held in external storage with its accessor
    /** applies the member's declared type to the value read

        @return a new reference to the value, or no value if an exception was raised
    */
    DLLLOCAL QoreValue evalMemberAccessorGet(QoreObject* self, const char* mem, const QoreMemberInfo& mi,
            ExceptionSink* xsink) const;

    //! writes a declared member whose value is held in external storage with its accessor
    /** @param value the value, which is borrowed

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int evalMemberAccessorSet(QoreObject* self, const char* mem, const QoreMemberInfo& mi,
            QoreValue value, ExceptionSink* xsink) const;

    //! performs a write operation on a member held outside the object
    /** for a declared member with accessors, an assignment calls the setter, and a removal or a deletion reads the
        value with the getter and then sets the member to no value; otherwise the class's write gate is called

        @param value the value to assign, which is borrowed; NOTHING for a removal or a deletion

        @return no value for an assignment, or the previous value for a removal or a deletion
    */
    DLLLOCAL QoreValue evalExternalMemberWrite(QoreObject* self, const char* member, QoreValue value,
            QoreMemberWriteOp operation, ExceptionSink* xsink) const;

    q_serializer_t serializer = nullptr;
    q_deserializer_t deserializer = nullptr;

    //! 1 if the class is SocketPollOperation or a subclass of it, 0 if not, -1 if not determined yet (qore#6839)
    /** the objects of these classes keep the socket and goal of their operation with the operation; set when first
        needed, by any thread, with the same value
    */
    mutable std::atomic<signed char> socket_poll_op_class{-1};

    qore_classid_t classID,          // class ID
        methodID;                    // for subclasses of builtin classes that will not have their own private data,
                                     // instead they will get the private data from this class

    // one memory location (adjacent bit-fields): a write of any of these bits races with a read of any other in
    // another thread, so they are written only while no other thread can use the class (when it is created, parsed or
    // built, before it is published); a flag written afterwards is an atomic of its own (see below, qore#7993)
    bool sys : 1,                         // system/builtin class?
        initialized : 1,                  // is initialized? (only performed once)
        static_init : 1,                  // has static initialization been called for the class?
        parse_init_called : 1,            // has parseInit() been called? (performed once for each parseCommit())
        parse_init_partial_called : 1,    // has parseInitPartial() been called? (performed once for each parseCommit())
        parse_init_constants_called : 1,  // has parseInitConstants() been called? (performed once for each parseCommit())
        pending_has_public_memdecl : 1,   // has a pending public member declaration in this class?
        owns_typeinfo : 1,                // do we own the typeInfo data or not?
        resolve_copy_done : 1,            // has the copy already been resolved
        has_new_user_changes : 1,         // does the class have new user code that needs to be processed?
        owns_ornothingtypeinfo : 1,       // do we own the "or nothing" type info
        pub : 1,                          // is a public class (modules only)
        final : 1,                        // is the class "final" (cannot be inherited)
        inject : 1,                       // has the class been injected
        gate_access : 1,                  // if the methodGate and memberGate methods should be called with a class access boolean
        committed : 1,                    // can only parse to a class once
        parse_resolve_hierarchy : 1,      // class hierarchy resolved
        parse_resolve_class_members : 1,  // class members resolved
        has_transient_member : 1,         // has at least one transient member
        parseCommitRuntimeInitDone : 1 = 0,   // has parseCommitRuntimeInit() been called?
        // re-export marker for cross-program imports.  Set by Program::
        // importClass(... reexport=True) on the host side; consulted by
        // qore_program_private::inheritParseImports() in ModuleManager's
        // child-Program creation paths to decide whether the symbol
        // propagates into a transitively-required module's parse context.
        // Default false preserves the historical "imports stay local"
        // semantic and avoids diamond conflicts with namespace-merged
        // public classes (e.g. those brought in via %requires) that the
        // host never opted to expose to %requires children.
        reexport : 1,
        raw_accepts_parameterized : 1,
        raw_construction_defaults_to_auto : 1,
        //! set when initializeHierarchy() has succeeded, so that it is not done again for each subclass
        /** The methods' inheritance lists are built there, and each subclass's hierarchy is initialized through its
            base classes (issue #6106)
        */
        hierarchy_initialized : 1 = false,
        //! set when abstract resolution installed concrete variants in this class or an uncommitted ancestor
        /** In an existing or a created method (AbstractMethodMap::parseInit()): the return types of the class's
            hierarchy are checked again then, as the installed variant is selected before the inherited ones checked
            when the class was initialized (parseResolveAbstract(); qore#7425).  Only a parsed hierarchy is rechecked:
            a committed ancestor was resolved before the class was initialized, and code loaded from compiled code or
            created at runtime is not checked.  Unlike abstract_method_created, a committed class does not propagate
            it (parseResolveAbstract() returns false for one).
        */
        abstract_dispatch_changed : 1 = false,
        //! a builtin class that belongs to no binary module, which is freed after every Program
        /** Set (setNotModuleDecl()) on the classes of the static system namespace (Qore::) when the namespace has
            been built, on the pseudo-classes and on the tombstone classes when they are created, and kept by copies;
            every other builtin class, whenever it is created, is a binary module's (isTypeOwnerModule(), qore#7533)
        */
        not_module_decl : 1 = false,
        //! the class was declared with the \c deprecated modifier: a reference to it raises a \c deprecated parse
        //! warning (qore#95)
        deprecated : 1 = false
        ;

    // the flags below were bits of the word above: they are written after the class can be in use by other threads, and
    // any write of a bit of the word races with the reads of the others (adjacent bit-fields are one memory location),
    // such as the lock-free read of initialized by the lookup of methods (qore#7993).  Each is a memory location of its
    // own; the hot paths that read them use relaxed loads, which compile to plain loads

    //! has a public member declaration somewhere in the hierarchy?
    /** Also set when a module adds a public member to a published class (module-jni)
    */
    std::atomic<bool> has_public_memdecl{false};
    //! keeps the private data of the class with an object until all the destructors of the object have run
    /** For a class without a destructor of its own: its default destructor does not release its private data, which
        qore_object_private::cleanup() releases after the destructors
        (QoreClass::setReleasePrivateDataAfterDestructors(), qore#8753); an atomic of its own, as a module can set it
        on a class that other threads can already find
    */
    std::atomic<bool> release_private_data_after_dtors{false};
    //! the builtin constructors of the class run the constructors of its base classes themselves
    /** (QoreClass::setConstructorRunsBaseClassConstructors(), qore#8874): set only before the constructors of the
        class are added (QoreClass::addConstructor() chooses the constructor variants of a class with the flag) and
        before the class is published, so a plain flag, which is read without a lock
    */
    bool ctor_runs_bcl = false;
    //! does the class have code affecting the signature to be processed?
    /** Also set when a module adds a member or a static variable to a published class (module-jni)
    */
    std::atomic<bool> has_sig_changes{false};
    //! abstract methods resolved
    /** Also set by QoreClass::runtimeResolveAbstractMethods() (with the lock of the registry of the data of classes
        held), which can resolve a published class again (module-jni)
    */
    std::atomic<bool> parse_resolve_abstract{false};
    //! set when the parent namespace was destroyed while this class was still referenced
    /** Distinguishes "the owning Program's namespace tree is gone" from "this class was
        never assigned a namespace": both leave decl_ns null, but only the former means the
        class must no longer be executed.  Written when the namespace that declared the class is destroyed, while
        copies of the class in other Programs can be in use
    */
    std::atomic<bool> ns_deleted{false};
    //! set when the class or one of its ancestors has created a method by resolving an abstract method
    /** Also set by QoreClass::runtimeResolveAbstractMethods() (with the lock of the registry of the data of classes
        held).  The inheritance lists of the methods of its subclasses are built again then (see
        parseUpdateAbstractAncestors(); qore#7307).  It is kept when the class is committed, as a class created at
        runtime checks it in its committed parent classes (runtimeUpdateAbstractAncestors()).  A variant installed in
        an existing method does not set it: the method is in the subclasses' lists already.  See also
        abstract_dispatch_changed.
    */
    std::atomic<bool> abstract_method_created{false};

    //! the placeholder class of a pending class, whose types are the types of the pending class until it is bound
    //! (qore#7703; see qore/intern/QorePendingClassIntern.h)
    /** Set when it is created, before it is shared, and never changed: not a bit-field, so that it is a memory location
        of its own, which the type checks of other threads read while the bit-fields above are written
    */
    bool pending_placeholder = false;
    //! true for an original builtin declaration that a binary module added to a Program's namespace at run time
    //! (qore#7540)
    /** It is owned by that Program's namespace, not by a module or the static system namespace, so it is mortal: the
        declaration lifetime system treats it as it treats a user declaration (isTypeOwnerSystem() is false).  Set
        under the runtime namespace write lock, and never cleared; atomic, as the declaration lifetime system can read
        it in another thread through a derived type that was made before it was set (released and acquired)
    */
    std::atomic<bool> program_local{false};

    std::vector<QoreGenericTypeParam> type_params;
    //! the resolved bounds of the type parameters (nullptr for a parameter without one), resolved when the class is
    //! initialized (see initializeIntern()); a value of a bounded type parameter has its bound in the class's code
    //! (qore#5774)
    type_vec_t type_param_bound_types;
    //! the resolved defaults of the type parameters (nullptr for a parameter without one), resolved with the bounds
    //! in the class's own Program, so that a copy imported into another Program keeps them (qore#6285)
    type_vec_t type_param_default_types;
    //! the defaults resolved at run time for a class loaded from compiled code (runtimeResolveTypeParamDefault());
    //! protected by qore_cache_stripe_lock()
    mutable type_vec_t runtime_default_types;
    std::vector<const QoreTypeInfo*> parameterized_vparents;

    int64 domain;                    // capabilities of builtin class to use in the context of parse restrictions
    //! the functional domains that deleting an object of the class needs (qore#9125): those of the qpp class property
    //! delete_dom of the class and of its builtin base classes
    int64 delete_domain = 0;

    //! the identity of this private class instance for the lifetime of the process
    /** Unlike the class ID, which a copy of a class keeps, and the address, which a later class can reuse after this
        one is freed, no other qore_class_private ever has this serial number.  A cache holding raw class or method
        pointers compares it with the serial of a live class to prove that the cached metadata is that class's.
    */
    const uint64_t instance_serial = qore_get_next_class_instance_serial();

    mutable QoreTypeOwnerReferenceCounter refs;  // existence references
    mutable QoreReferenceCounter const_refs; // constant references
    //! references to the values of the static variables: one for each Program that shares them
    /** The Program that creates the class holds the first one; a Program that inherits the class takes one with
        varRef(), which never takes one once the count has reached zero, so the values are released exactly once.
        A Program releases its reference when its data is cleared (clear()), or when it is deleted without having been
        cleared (deleteClassData() or deref()); the Program that releases the last one releases the values (see
        releaseVarValues()), and so does the Program that defines the class when it releases its own, even if other
        Programs still share them: the code of the class cannot run once its Program is deleted, and a Program stored
        in one of the values would otherwise keep them, and itself, alive.  The other Programs see NOTHING afterwards.
        The variables themselves are deleted only when data_refs reaches zero.

        A Program created from a Program whose data is being cleared or has been cleared (for example by a destructor
        that the release of the values runs) does not take one (see QoreClassList): it sees the values until that
        Program releases them, and NOTHING afterwards, and it can never keep the values, nor itself, alive by being
        stored in one of them.
    */
    mutable QoreReferenceCounter var_refs;

    //! set once the values of the static variables have been released; see releaseVarValues()
    std::atomic<bool> values_released{false};

    //! references to the static variable objects: one for each Program that has not deleted its class data yet
    /** Each Program sharing the class takes one (the Program that creates the class holds the first one, and
        pgmRef() takes one for each other Program), and releases it exactly once, after its reference in var_refs, if
        any: with deleteClassData() when its namespaces' data is deleted, or with deref() when it releases the class
        without having done so.  The variables (QoreVarMap::del()) are deleted only by whoever releases the last
        one, so they are deleted exactly once, and only after the last Program that can run code reading them (its
        parse tree or native code holds QoreVarInfo pointers) has deleted its class data.

        This is separate from var_refs because a Program can share the class without sharing the values of its
        static variables (see var_refs): its code still reads the variables, whose values are then NOTHING; and two
        Programs deleted at the same time in different threads must not both delete the variables.
    */
    mutable QoreReferenceCounter data_refs;

    //! the next class whose constants have been released and whose references to those of its parent classes are to be
    //! given back, and true while the class is in such a list; under the lock of the registry of ancestries
    /** Links in the class itself, as the release allocates nothing (qore#7841) and is not recursive: a hierarchy can
        be deeper than the stack of the thread; see releaseDataCascade()
    */
    mutable const qore_class_private* next_released_consts = nullptr;
    mutable bool released_consts_listed = false;
    //! as \a next_released_consts, for the static variables
    mutable const qore_class_private* next_released_data = nullptr;
    mutable bool released_data_listed = false;
    //! true while the class holds references to the constants and static variables of each of its parent classes, and
    //! each of these does too; see holdParentData(); under the lock of the registry of ancestries
    mutable bool parent_data_held = false;
    //! true once the data of an ancestor was found to be released, so the class never holds that of its parent classes;
    //! see holdParentData(); under the lock of the registry of ancestries
    /** holdParentData() never raises a count that is zero, so another search of the hierarchy, for each Program that
        takes the class, would end in the same way
    */
    mutable bool parent_data_lost = false;

    unsigned num_methods, num_user_methods, num_static_methods, num_static_user_methods;

    // type information for the class, may not have a pointer to the same QoreClass
    // as the actual owning class in case of a copy
    QoreClassTypeInfo* typeInfo = nullptr;
    QoreClassOrNothingTypeInfo* orNothingTypeInfo = nullptr;

    //! The class that this class is injected in place of (Program::importClass() with injection), referenced by this
    //! class (qore#7664)
    /** The Program that owns that class can be deleted before this class, whose type checks still compare it with
        that class; the reference is released when this class is destroyed (~qore_class_private()).  While it is held,
        the deletion of that Program keeps that class as a survivor, with the declarations that it names, as for any
        declaration referenced from outside the Program (QoreTypeOwnerBatch).  Set when the class is made: by the
        import constructor, whose class is new, so that no class reaches it; or by the AOT loader, which refuses a
        class that a class reaches through the classes that it references (the classes that they are injected in place
        of, their base classes and import sources) once the base classes of all the blobs loaded together, and of the
        source compiled with them, are attached, also when the load or the compile fails after base classes were
        attached (QoreAOTBinaryDeserializer::checkClassInjectionCycles())
    */
    const qore_class_private* injectedClass = nullptr;

    //! The class that this class was imported from in another Program, referenced by this class (issue #5790)
    /** An imported class shares the types of its source (the type of "self", the types of its members and method
        signatures, its parent classes), which the source Program frees when it is deleted otherwise
    */
    qore_class_private* import_source = nullptr;

    //! The references to the data of the ancestors that a builtin class of a Program got after it was added there
    /** The entry of a class in a Program's class list references the ancestors that the class has when the entry is
        made (see QoreClassParentRefs).  A builtin class that a binary module added to a Program, and its import copies,
        can get further ones when the module completes a parent class (rebuildAncestors()): the class references the
        constants and static variables of these itself, until its own end or until it is retired, as it does not know
        the entries.  No Program counts these references as its own, so that it does not delete the objects that only
        the constants of such an ancestor hold before it clears them (see collectConstantValues()).  Changed under the
        lock of the registry of ancestries, or when no other thread can complete the class any more
    */
    QoreClassLateParentRefs late_parents;

    // common "self" local variable for all constructors
    mutable LocalVar selfid;

    // class "signature" hash for comparing classes with the same name from different program objects at runtime
    SignatureHash hash;

    // user-specific data
    const void* ptr = nullptr;

    // managed user-specific data
    AbstractQoreClassUserData* mud = nullptr;

    // pointer to new class when copying
    mutable QoreClass* new_copy = nullptr;

    //! the source Program of the class (the Program that created it, or the source of an imported class)
    /** Atomic: method calls read it in any thread sharing the class (see qore_get_method_pgm_context()) while the
        Program deleting its class data clears it (deleteClassData()); it is taken with exchange() when released, so
        it is released once
    */
    std::atomic<QoreProgram*> spgm{nullptr};

    //! returns true if a base class of the class, at any level, has its code in the Program of a module other than
    //! the class's own Program
    /** The methods that such a class inherits run in the Program of the module, where the code that created the
        object is not on the stack: the object records the restrictions of the code that creates it (qore#6844)
    */
    DLLLOCAL bool spansPrograms() const;

    //! the ID of the source Program that released the class with deleteClassData(), or 0
    /** Set before spgm is cleared there: from then on, the namespace of the class is destroyed with that Program in
        its thread, so method calls in other threads do not use it (see qore_get_method_pgm_context() and
        getMethodForEval()).  The ID identifies the Program: its address can be given to a Program created after it
        was deleted, which would have been taken for it.
    */
    std::atomic<qore_program_id_t> released_spgm_id{0};

    //! true once the teardown of the source Program has closed it, while it waits for the threads in it to leave
    /** A lookup of a method of the class made by another thread is refused from then on
        (QoreProgramLookupEntry::enter()); the IR inline method cache, which skips the lookup, leaves the call to it
        (qore#8466).  Set by QoreClassList::markSourceClosed(), for the classes whose source Program it is; never
        cleared
    */
    std::atomic<bool> source_closed{false};

    //! true once a call has found that the source Program has module lifetime (see
    //! qore_program_has_module_lifetime()): it stays allocated while any code can run, so a call from another Program
    //! needs neither the lock nor a reference to it (see getSourceProgramForCall()); never cleared
    mutable std::atomic<bool> spgm_module_lifetime{false};

    //! the ID found by getCleanupProgramId(), or 0
    mutable std::atomic<qore_program_id_t> cleanup_pgm_id{0};

    // the state of the ancestry of the class (qore#7614): a builtin class is created by a module at run time with
    // QoreClass::addBaseClass(), which adds the ancestors of the parent class to the class's list of ancestors
    // (BCList::sml).  A module that creates classes lazily (the jni module) can create a subclass of a class while the
    // parent class's own base classes are still being added; the ancestors that the parent class gets afterwards are
    // then added to the subclass when the ancestry of the parent class is final (see closeBuiltinAncestry()).  Not
    // bitfields: written after the class can be in use; the registry of ancestries in QoreClass.cpp holds the links
    // between the classes, under its lock, which is also held when these are written

    //! true when all of the class's own base classes have been added; false only for a builtin class until it is closed
    std::atomic<bool> ancestry_closed{true};
    //! true when the class is closed and the ancestries of all its parent classes are final
    std::atomic<bool> ancestry_final{true};
    //! true while the class is registered as a subclass of a class whose ancestry is not final
    std::atomic<bool> ancestry_linked{false};
    //! true while subclasses are registered with the class
    std::atomic<bool> ancestry_parent{false};
    //! true for a builtin class whose base classes are added after it is created (QoreBuiltinClass); no base class may
    //! be added to it once it is closed; written when the class is created
    bool ancestry_opened = false;

    // the state of the data that a builtin class derives from its parent classes (qore#7701): its members (the
    // members imported from the parent classes and the member initialization list).  A builtin class created while one
    // of its parent classes still gets base classes, methods and members (see the ancestry state above) takes what the
    // parent class has when the subclass is registered (QoreNamespace::addSystemClass(), finalizeBuiltin()), and the
    // rest once the data of the parent class are final: when the parent class is finalized (finalizeBuiltin(), from
    // QoreNamespace::addSystemClass() or QoreClass::finalizeBuiltinWithoutRegistration()) and the data of all of its
    // own parent classes are final.  The registry of the data in QoreClass.cpp holds the links between the classes under its lock, which is
    // also held when these are written once the class is registered

    //! true when the class is registered (or copied) and the data of all its parent classes are final; false for a
    //! builtin class until then, and for a class that inherits a class whose data are not final
    std::atomic<bool> data_final{true};
    //! true while the class is registered as a subclass of a class whose data are not final
    std::atomic<bool> data_linked{false};
    //! true while subclasses are registered with the class
    std::atomic<bool> data_parent{false};
    //! true if the class imported the members of a parent class whose data were not final
    //! (BCNode::initializeMembers()); written by the thread that builds the class before it is registered, then under
    //! the lock of the registry
    bool data_partial = false;
    //! true once finalizeBuiltin() has run; written by the thread that builds the class
    bool builtin_finalized = false;
    //! the parent classes whose abstract methods the class has not merged yet, as their data were not final
    //! (mergeAbstract()); merged once they are (qore#7702); written by the thread that builds the class before it is
    //! registered, then under the lock of the registry
    std::vector<qore_class_private*> abstract_deferred;

    // the state of the resolution of the abstract methods of a builtin class by
    // QoreClass::runtimeResolveAbstractMethods() (qore#7993), which module-jni calls for a class before it publishes
    // it and again for each copy of it that it adds to a Program (QoreClass(const QoreClass&), which shares this
    // private data), from any thread.  The resolution of a class depends on the class and on all its ancestors (the
    // concrete variants of their methods, the methods that their resolutions created): each class has a generation
    // that every such change increments, and a resolution records the sum of the generations of the class and of its
    // ancestors that it resolved with.  A call that finds the same sum (acquire loads) returns without a write; any
    // other call takes the lock of the registry of the data of classes (DataRegistry::lck in QoreClass.cpp), checks
    // again under it and resolves, so that two calls never write the data of the class at once

    //! the generation of the abstract resolution input of the class: incremented (release) when a normal method or a
    //! variant of one is added (addBuiltinMethod()), when a base class is added (linkBaseClass()), when the relaxed
    //! matching of abstract variants is set, and by a resolution of the class that resolved a variant (and possibly
    //! created a method, which its subclasses' resolutions use)
    std::atomic<uint64_t> abstract_gen{0};
    //! the sum of the generations of the class and of its ancestors (abstractGenerationSum()) that the last
    //! resolution by QoreClass::runtimeResolveAbstractMethods() resolved with, or NotResolvedGeneration; stored
    //! (release) under the lock of the registry of the data, after the resolution
    std::atomic<uint64_t> abstract_resolved_gen{NotResolvedGeneration};
    //! the value of abstract_resolved_gen of a class that was never resolved
    static constexpr uint64_t NotResolvedGeneration = ~static_cast<uint64_t>(0);
    //! the value of abstract_resolved_gen of an import copy of a class that QoreClass::runtimeResolveAbstractMethods()
    //! resolved (relinkCopiedData()): the copy is completed as the class is (qore#7702), and its own next call resolves
    //! it, as no sum of generations reaches this value
    static constexpr uint64_t CopiedResolvedGeneration = ~static_cast<uint64_t>(0) - 1;

    //! returns true if QoreClass::runtimeResolveAbstractMethods() has resolved the class (qore#7993): the abstract
    //! methods that the class merges later from parent classes whose data were not final are resolved as it resolves
    //! them (AbstractMethodMap::runtimeInit(), qore#7702)
    DLLLOCAL bool runtimeAbstractResolved() const {
        return abstract_resolved_gen.load(std::memory_order_acquire) != NotResolvedGeneration;
    }

    //! increments the generation of the abstract resolution input of the class (qore#7993)
    DLLLOCAL void bumpAbstractGeneration() {
        abstract_gen.fetch_add(1, std::memory_order_acq_rel);
    }

    //! returns the sum of the generations of the abstract resolution input of the class and of its ancestors, from
    //! the list of the ancestors as it is now (qore#7993)
    DLLLOCAL uint64_t abstractGenerationSum() const;

    //! true if the class is reached through more than one path in the hierarchy of a class whose objects are created
    /** Set by markMultiPathAncestors() when the first object of such a class is created; the base classes of a class
        without a constructor are then walked once for each object (see BCEAList::visitNoConstructorClass(),
        qore#6513).  Once set, it is never cleared; it costs a class that is reached through one path in another
        hierarchy only the record of the walk.
    */
    mutable std::atomic<bool> multi_path{false};

    //! the cached result of runtimeOverridesPrivateParentMethod(): -1 if not computed yet
    mutable std::atomic<int8_t> overrides_private_parent_method{-1};


    //! true if the source Program had a sandbox manager when it released the class (see isSandboxedCode())
    /** Set with released_spgm_id, under dataLock()
    */
    std::atomic<bool> released_sandboxed{false};

    //! true if the parse options of the source Program restricted a domain that a host grant lends when it released
    //! the class (qore#8007; see qore_object_private::lentStateDeniedIntern())
    /** Set with released_spgm_id, under dataLock()
    */
    std::atomic<bool> released_lent_restricted{false};

    //! true if the source Program was that of a user module when it released the class: the export boundary of the
    //! module applies to the class for sandboxed code from then on, too (qore#9252; see
    //! QoreReflectionCaller::canSeeClass())
    /** Set with released_spgm_id, under dataLock()
    */
    std::atomic<bool> released_in_module{false};

    //! the IDs of the Programs that created the source Program, if released_in_module is set: the export boundary does
    //! not apply to them (qore#9252)
    /** Set with released_spgm_id and read under dataLock(); empty for the Program of a module that was not loaded into
        a Program container
    */
    std::vector<qore_program_id_t> released_creators;

    //! the lent-domain gate of the class (qore#8007): true once the parse options of its source Program restricted a
    //! domain that a host grant lends; never cleared
    /** Shared with the options of the source Program (qore_program_lent_gate()), which set it before they publish
        such options, so that it is set for the classes declared before the Program was restricted, too, and kept by
        the class once the Program released it (a superset of released_lent_restricted); nullptr for a class created
        without a Program (whose code is not restricted: see qore_object_private::lentStateDeniedIntern()).  Copies
        of the class share their source Program, and with it the gate: it is initialized here, from \a spgm (declared
        before it), by every constructor.  Read by qore_owner_rules_active(): the rules of the non-public members and
        methods of objects that the code of the class is subject to are checked only if it is set or code in the
        process is sandboxed
    */
    std::shared_ptr<std::atomic<bool>> lent_gate{qore_program_lent_gate(spgm.load(std::memory_order_relaxed))};

    // if the souorce program should be dereference when the class is destroyed
    bool deref_source_program = true;

    //! true if the class holds a dependency reference (qore_program_private::depRef()) on its source Program
    /** A builtin class that a module creates for a Program with QoreBuiltinClass(QoreProgram*, ...) and does not add to
        a namespace of the Program is held only by its objects, so nothing clears its source Program when that Program
        is deleted (qore#7797).  The dependency reference keeps the Program's memory allocated for as long as the class
        exists: a call of a method of the class finds that the Program has been deleted and raises PROGRAM-ERROR (see
        getSourceProgramForCallSlow()), and the address cannot be reused for another Program that would then be taken
        for the class's source Program (see ownedByProgram()).  Mutually exclusive with deref_source_program.
    */
    bool dep_source_program = false;

    //! true if sandboxed code declared the class: when the class was committed, a sandbox that does not trust its code
    //! governed its Program (qore#6843, qore#7635)
    /** Its code has no private access to the members and methods that a class that trusted code declared declares
        (see sandboxDeniesPrivateAccess()); set in parseCommit(), copied with the class
    */
    bool sandbox_ctx = false;

    //! true if sandbox_ctx is set and the class inherits a member that a class that trusted code declared declares
    //! private or private:internal (qore#6843)
    /** Read by the inline member access check for the code of the class on its own objects
        (runtimeCheckMemberAccess()), which then checks the member out of line; set in parseCommit(), copied with the
        class
    */
    bool sandbox_private_members = false;

    //! true if the class or a base class has a non-public member that a class protected from sandboxed serialization
    //! declares (see sandboxSerializationProtected(), qore#7146); set in parseCommit(), copied with the class
    bool sandbox_serial_state = false;

    //! true if the class or a base class has a non-transient non-public member that a class protected from sandboxed
    //! serialization declares: sandboxed code cannot deserialize the class (qore#7146); set in parseCommit(), copied
    //! with the class
    bool sandbox_deserial_refused = false;

    //! true while the wrapper that created the class (cls) holds the reference to the values in var_refs that it
    //! took with the class; see takeWrapperVarRef()
    bool cls_var_ref = true;

    //! the copies of the class (see QoreClass::QoreClass(const QoreClass&)) that hold a reference in var_refs
    /** A copy takes one if the values are still shared (varRef()); a class list entry takes it over when the copy is
        added (QoreClassList), and another holder releases it with the copy (derefClass(), ~QoreClass()); see
        takeWrapperVarRef().  Guarded by dataLock().
    */
    std::set<const QoreClass*> var_ref_wrappers;

    // the module that defined this class, if any
    std::string from_module;

    //! the restriction classes (QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) that the runtime of the class's
    //! uncontrolled-API builtins enforces (qore#7832)
    /** The default of the module whose init function (or QoreModuleEnforcementScope) created the class, 0 otherwise
        and for a class created with QoreBuiltinClass(QoreProgram*, ...); all classes for the classes of the static
        system namespace (setNotModuleDecl()), which run no foreign code; QoreClass::setEnforcedDomains() sets it.
        Copied with the class
    */
    int64 enforced_dom = 0;

    //! true if the class was created with the uncontrolled-API functional domain: a builtin class of the domain, whose
    //! own runtime enforces enforced_dom (qore#7832)
    /** A class that has the domain only from its parent classes (a class written in %Qore that inherits a Java class)
        is refused what its parents are refused (see getUncontrolledApiImpliedDomain()).  Copied with the class
    */
    bool own_uncontrolled = false;

    // class language
    std::string lang = "Qore";

    // class key-value store
    typedef std::map<std::string, QoreValue> kvmap_t;
    kvmap_t kvmap;

    DLLLOCAL qore_class_private(QoreClass* n_cls, std::string&& nme, std::string&& path, int64 dom = QDOM_DEFAULT,
            QoreClassTypeInfo* n_typeinfo = nullptr);

    //! makes the import copy of a class (Program::importClass())
    /** Only called while the parse lock for the QoreProgram owning \a old is held.

        Strong exception guarantee (qore#7708): if the copy fails (an allocation, or the copy of the class's managed
        user data), the parts made are released, and \a old and what it references are as they were: the
        \c new_copy pointers of \a old and of the functions of its methods, the reference counts of \a old, of its
        source Program and of \a injectedClass, and the registry of ancestries (relinkCopiedAncestry() undoes its own
        changes).
    */
    DLLLOCAL qore_class_private(const qore_class_private& old, qore_ns_private* ns, QoreProgram* spgm,
            const char* nme, bool inject, const qore_class_private* injectedClass, q_setpub_t set_pub);

    //! Sets a key value in the class's key-value store
    /** @param key the key to store
        @param value the value to store

        @return any value previously stored in that key; must be dereferenced by the caller

        @since %Qore 1.0
    */
    DLLLOCAL QoreValue setKeyValue(const std::string& key, QoreValue val);

    //! Sets a key value in the class's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param value the value to store; must be already referenced for storage

        @return returns \a value if another value already exists for that key, otherwise returns no value

        @note if \a value is returned, the caller must dereference it

        @since %Qore 1.0
    */
    DLLLOCAL QoreValue setKeyValueIfNotSet(const std::string& key, QoreValue val);

    //! Sets a key value in the class's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param value the string to store; will be converted to a QoreStringNode if stored

        @param returns true if the value was set, false if not (a value is already in place)

        @note All class key-value operations are atomic

        @since %Qore 1.0
    */
    DLLLOCAL bool setKeyValueIfNotSet(const std::string& key, const char* str);

    //! Returns a referenced key value from the class's key-value store
    /** @param key the key to check

        @return the value corersponding to the key; the caller is responsible for dereferencing the value returned

        @since %Qore 1.0
    */
    DLLLOCAL QoreValue getReferencedKeyValue(const std::string& key) const;

    //! Returns a referenced key value from the class's key-value store
    /** @param key the key to check

        @return the value corersponding to the key; the caller is responsible for dereferencing the value returned

        @since %Qore 1.0.13
    */
    DLLLOCAL QoreValue getReferencedKeyValue(const char* key) const;

    // Find a constant entry by name
    DLLLOCAL const ConstantEntry* findConstantEntry(const char* name) const;

    //! the declarations with a name visible in the class (issue #3286)
    struct name_kinds_t {
        const qore_class_private* member = nullptr;
        const qore_class_private* constant = nullptr;
        const qore_class_private* var = nullptr;

        DLLLOCAL unsigned count() const {
            return (member ? 1 : 0) + (constant ? 1 : 0) + (var ? 1 : 0);
        }

        DLLLOCAL bool operator==(const name_kinds_t& o) const {
            return member == o.member && constant == o.constant && var == o.var;
        }
    };

    //! returns the class with an accessible constant with the name in the hierarchy, without initializing it; \a top
    //! is true when the lookup is made from the class itself
    DLLLOCAL const qore_class_private* parseFindConstantOwnerNoInit(const char* cname, bool top) const;
    DLLLOCAL const qore_class_private* parseFindConstantOwnerNoInit(const char* cname, bool top,
            std::vector<const qore_class_private*>& seen) const;

    //! returns the declarations with the name visible in the class
    DLLLOCAL name_kinds_t parseGetNameKinds(const char* n) const;

    //! adds the names of the constants, members and static variables of the hierarchy
    DLLLOCAL void parseGetHierarchyNames(std::set<std::string>& names,
            std::vector<const qore_class_private*>& seen) const;

    //! raises the language-traps warning for names that are a constant and a member or static variable (issue #3286)
    DLLLOCAL void parseCheckNameKindClashes(QoreProgram* pgm);

    // add a base class to this class
    DLLLOCAL void addBaseClass(QoreClass* qc, bool virt);

private:
    //! See releaseConstantCascade() and releaseVariableCascade()
    template <typename F, QoreReferenceCounter qore_class_private::*Count, std::atomic<bool> BCNode::*Holds,
        const qore_class_private* qore_class_private::*Next, bool qore_class_private::*Listed>
    DLLLOCAL void releaseDataCascade(F& release) {
        bool holds = false;
        // another thread can add nodes to a class whose ancestry is not final; such a class holds nothing
        if (scl && ancestryFinal()) {
            for (const BCNode* n : *scl) {
                if ((n->*Holds).load(std::memory_order_acquire)) {
                    holds = true;
                    break;
                }
            }
        }
        if (!holds) {
            release(*this);
            return;
        }
        // the classes whose last reference was released, in the order in which this happened; a class is in one list
        // only: a Program that is created from one whose data is being released references the constants and variables
        // again, and can release them while another thread has the class in its list, which gives back the references
        // to the parent classes then
        const qore_class_private* first = nullptr;
        const qore_class_private* last = nullptr;
        auto append = [&first, &last](const qore_class_private* qc) {
            if (qc->*Listed) {
                return;
            }
            const_cast<qore_class_private*>(qc)->*Listed = true;
            if (last) {
                const_cast<qore_class_private*>(last)->*Next = qc;
            } else {
                first = qc;
            }
            last = qc;
        };
        std::unique_lock<std::mutex> al = lockAncestry();
        append(this);
        while (first) {
            qore_class_private* qc = const_cast<qore_class_private*>(first);
            first = qc->*Next;
            if (!first) {
                last = nullptr;
            }
            qc->*Next = nullptr;
            qc->*Listed = false;
            al.unlock();
            release(*qc);
            al.lock();
            // a class at the top of the hierarchy has no parent classes; whoever releases the last reference gives the
            // references back, if the class is referenced again
            if (!qc->scl || (qc->*Count).reference_count()) {
                continue;
            }
            qc->parent_data_held = false;
            for (BCNode* n : *qc->scl) {
                if ((n->*Holds).exchange(false, std::memory_order_acq_rel)
                        && (n->sclass->priv->*Count).ROdereference()) {
                    append(n->sclass->priv);
                }
            }
        }
    }

public:

    // add a base class to this class with explicit access level
    DLLLOCAL void addBaseClass(QoreClass* qc, ClassAccess access, bool virt);

    //! Marks a builtin class as having base classes still to be added (see ancestry_closed, qore#7614)
    /** Called by the constructors of QoreBuiltinClass, before the class can be used by another thread; the class is
        closed by closeBuiltinAncestry()
    */
    DLLLOCAL void openBuiltinAncestry() {
        ancestry_opened = true;
        ancestry_closed.store(false, std::memory_order_relaxed);
        ancestry_final.store(false, std::memory_order_relaxed);
        // its data (members) are final once it is finalized (finalizeBuiltinData(), qore#7701)
        setDataFinal(false, std::memory_order_relaxed);
    }

    //! Marks the base classes of a class that is never registered as all added; see closeBuiltinAncestry()
    /** Used for the pseudo-classes, which are complete when they are closed: their data are final too (qore#7701)
    */
    DLLLOCAL static void closeAncestry(QoreClass& qc) {
        qc.priv->closeBuiltinAncestry();
        qc.priv->setDataFinal(true);
#ifdef DEBUG
        assert(qc.priv->dbgCheckAccessorState().empty());
#endif
    }

#ifdef DEBUG
    //! Asserts that no class is registered in the registry of ancestries (after the static system namespace is set up)
    DLLLOCAL static void assertNoAncestryLinks();

    //! Returns true if \a child is registered as a subclass of \a parent (for tests; qore#7614)
    DLLLOCAL static bool isAncestryLinked(const qore_class_private& child, const qore_class_private& parent);
#endif

    //! Marks the base classes of a builtin class as all added (qore#7614)
    /** Called by the public QoreClass::initializeBuiltin() and by finalizeBuiltin(), not by the recursion of
        initializeBuiltin() into the parent classes (a parent class can still be getting base classes then).  If the
        ancestries of all of the class's parents are final, the ancestry of the class is final too: the ancestors that
        the class got after a subclass inherited it are added to the subclass, and so on for the subclasses whose ancestries
        are then final.  Idempotent.
    */
    DLLLOCAL void closeBuiltinAncestry();

    //! Removes the class from the registry of ancestries; called when the class is destroyed (qore#7614)
    DLLLOCAL void dropAncestryLinks();

    //! Builds the list of ancestors again as a build from scratch builds it, and publishes it (qore#7614)
    /** Called with the lock of the registry of ancestries held, when parent classes got base classes after this class
        inherited them; on an error the list is not changed (and -1 is returned).  The classes of the replaced entries,
        whose references the caller takes over, are added to \a released, to be released without the lock, and the
        references to the data of late ancestors that the new list does not have to \a gone, to be released before them
    */
    DLLLOCAL int rebuildAncestors(std::vector<QoreClass*>& released, QoreClassLateParentRefs& gone);

    //! Locks the registry of ancestries if the class's list of ancestors can be appended to by another thread
    /** The list of ancestors of a class inheriting a class whose ancestry is not final is appended to by the thread
        that completes the ancestry of the parent class (qore#7614); every other append to it must hold the lock then
    */
    DLLLOCAL static std::unique_lock<std::mutex> lockAncestryIfLinked(const qore_class_private& qc);

    //! Locks the registry of ancestries (qore#7614)
    DLLLOCAL static std::unique_lock<std::mutex> lockAncestry();

    //! Returns true if QoreClass::rescanParents() must lock the registry of ancestries: if any class is registered
    //! with a parent class whose ancestry is not final (qore#7614)
    DLLLOCAL static bool rescanNeedsAncestryLock();

    //! Returns true if the ancestry of the class is final: the class and all its ancestors have all their base classes
    DLLLOCAL bool ancestryFinal() const {
        return ancestry_final.load(std::memory_order_acquire);
    }

    //! Returns true if the data that the class derives from its parent classes (its members) are final (qore#7701)
    DLLLOCAL bool dataFinal() const {
        return data_final.load(std::memory_order_acquire);
    }

    //! Registers a builtin class whose data are complete when it is published (qore#7701)
    /** Called at the end of finalizeBuiltin(): the class is registered with each parent class whose data are not
        final, to get the rest of the data that it derives from them when they are; if there is none, the data of the
        class are final (completed first if it took data from a parent class whose data were not final then), and so
        are those of its registered subclasses that are then complete in turn (completeBuiltinData()).

        Basic exception guarantee (only std::bad_alloc can be thrown): if the registration fails, it is undone and the
        class keeps the members that it has; if the completion of the class or of one of its subclasses fails, the
        registry stays consistent: a class whose new members could not be built keeps its old ones (they are published
        as a whole), stays registered with the parent class whose completion failed and is not final, and is never
        completed; the subclasses not reached yet keep their registered subclasses and are not final either (the
        class that was finalized is final; the exception propagates from finalizeBuiltin(), so that
        QoreNamespace::addSystemClass() does not add the class).
    */
    DLLLOCAL void finalizeBuiltinData();

    //! Builds the members that the class derives from its parent classes again, now that they are final (qore#7701)
    /** Called with the lock of the registry of the data held, once the data of all the class's parent classes are
        final: the members are built again (rebuildBuiltinMembers()) if the class imported the members of a parent
        class whose data were not final.  They are published so that other threads can read them meanwhile
        (QoreMemberMap::publishGeneration(), member_init_cur).

        The abstract methods of the parent classes that the class did not merge (abstract_deferred) are merged for the
        first time (qore#7702).  A class that is not published yet (methodsShared()) resolves them again as it resolved
        them (AbstractMethodMap::runtimeInit() if QoreClass::runtimeResolveAbstractMethods() resolved it, otherwise
        as parseResolveAbstract() does), which can add methods to the class and build the inheritance lists of its
        methods again.  A published class changes only its map of abstract methods: they are merged and resolved in a
        copy of the map (stagedResolveAbstract()), which is swapped with it under the lock (see AbstractReadGuard);
        its methods and their inheritance lists, which lookups and calls read without a lock, are not changed.

        The lock is held: the completion takes no other lock than the leaf locks of the data of classes, and runs no
        Qore or module code (the lock order is a Program's parse lock, then the locks of a module, then a root
        namespace's runtime lock, then the lock of the registry of the data, then the locks of the data of classes).
    */
    DLLLOCAL void completeBuiltinData();

    //! Builds the members of the class again from its own members and those of its parent classes, and publishes
    //! them with a new member initialization list (qore#7701)
    DLLLOCAL void rebuildBuiltinMembers();

    //! Merges the abstract methods \a mm of a parent class into \a target: the map of the abstract methods of the
    //! class, or the map in which they are completed (see mergeAbstract(), completeBuiltinData()); the methods of the
    //! class are only read
    DLLLOCAL void mergeAbstractFrom(const AbstractMethodMap& mm, AbstractMethodMap& target) const;

    //! Returns the abstract methods of the parent class \a p to merge into a subclass: its map if its data are final,
    //! otherwise \a copy, which gets a copy of its map made under the lock of the registry of the data (qore#7702)
    /** The merge itself runs without the lock: it reads the methods of the subclass, whose types a parse can resolve
        (AbstractReadGuard: the lock is a leaf)
    */
    DLLLOCAL static const AbstractMethodMap& abstractMergeSource(const qore_class_private& p, AbstractMethodMap& copy);

    //! Resolves the abstract variants of \a staging, a copy of the map of the abstract methods of the class, without a
    //! change to the class (qore#7702)
    /** Called with the lock of the registry of the data held, by the completion of the abstract methods of a published
        class and by QoreClass::runtimeResolveAbstractMethods() for a published class.  An abstract variant is resolved
        (moved to the saved variants of its method) when a concrete variant of the class's own method of the name
        implements it, or when a concrete variant of a parent class implements it and a call of the method of the name
        on an object of the class reaches it (runtimeDispatchReaches()) with the access that
        AbstractMethodMap::runtimeInit() would give it in the method that it creates (the access of the variant,
        restricted by the abstract declaration unless the class reaches the parent class publicly, qore#7277).  Unlike
        AbstractMethodMap::runtimeInit(), no method is created or changed and no inheritance list is built again, as
        lookups and calls read them without a lock: a variant that only a method created for it would reach, or reach
        with that access, stays pending, so that the class is abstract (the documented limit of qore#7702).

        The generation of the class (bumpAbstractGeneration()) is not incremented for the variants resolved: no method
        is created (abstract_method_created stays as it is), and the registered subclasses, whose resolutions read
        it, merge the map of the class when they are completed, after it is replaced.

        @return the number of the variants resolved, and of those that a parent class implements but that a call does
        not reach
    */
    struct StagedResolution {
        //! the number of the abstract variants resolved
        unsigned resolved = 0;
        //! the number of the abstract variants that a parent class implements but that a call does not reach
        unsigned unreached = 0;
    };
    DLLLOCAL StagedResolution stagedResolveAbstract(AbstractMethodMap& staging) const;

    //! Resolves the abstract methods of a published class for QoreClass::runtimeResolveAbstractMethods() (qore#7702)
    /** The lock of the registry of the data is held.  The map of the abstract methods is resolved in a copy
        (stagedResolveAbstract()), which replaces it only if the data of the class are not final: readers of the map
        of a class whose data are final do not take the lock (AbstractReadGuard).  The map of a class whose data are
        final is not changed (an abstract variant that a method added to an ancestor after the class was published
        would implement stays pending); a class resolved before a change of its own or of its ancestors is resolved
        again before it is published (finalizeBuiltin())
    */
    DLLLOCAL void resolveAbstractStaged();

    //! Returns true if a call of the method \a mname on an object of the class reaches the concrete variant \a v of
    //! a parent class: through the class's own method of the name or, if it has none, the method that the lookup by
    //! name finds in the parent classes, and its inheritance list (qore#7702); \a path_access is set to the access of
    //! the path to the variant: the more restrictive of the access of the path to the method found (Public for the
    //! class's own method) and of the access of the entry of \a v's method in its inheritance list
    DLLLOCAL bool runtimeDispatchReaches(const char* mname, const MethodVariantBase* v, ClassAccess& path_access)
        const;

    //! Returns true if code in other threads can look up and call the methods of the class without a lock: the class
    //! is reachable, or one of its registered subclasses is, as its lookups read the methods of the class (a class
    //! finalized without registration, QoreClass::finalizeBuiltinWithoutRegistration(), or a parent class published
    //! after its subclass); the lock of the registry of the data is held (qore#7702)
    /** The registered subclasses of a class whose data are not final are all registered with it, as their data are
        not final either: they are found in the registry.  The links to them are dropped when the data of the class
        are complete; a class that a published subclass reached then keeps the answer (subclass_shared), so that a
        later resolution of the class (QoreClass::runtimeResolveAbstractMethods()) does not change its methods.
    */
    DLLLOCAL bool methodsShared() const;

    //! Completes the abstract methods of a published class in a map of its own, swapped with its map; the lock of the
    //! registry of the data is held (qore#7702)
    DLLLOCAL void completeAbstractStaged(const std::vector<qore_class_private*>& deferred);

    //! Resolves the abstract methods of the class as parseResolveAbstract() does, without the recursion into the
    //! parent classes
    DLLLOCAL void resolveAbstractIntern();

    //! Removes the class from the registry of the data; called when the class is destroyed (qore#7701)
    DLLLOCAL void dropDataLinks();

    //! Registers the copy of a class whose data were not final when its members were copied (qore#7701)
    /** Called in the constructor of the import copy: the copy took the members that the class had, and is registered
        with each of its parent classes whose data are not final, to be completed as the class is; if none is left (the
        class was completed while it was copied, or it was not registered yet), it is completed at once.  If this
        fails, the registration is undone.
    */
    DLLLOCAL void relinkCopiedData(const qore_class_private& old);

#ifdef DEBUG
    //! Returns the number of links of the registry of the data (for tests; qore#7701)
    DLLLOCAL static size_t dataLinkCount();

    //! Asserts that no class is registered in the registry of the data (after the static system namespace is set up)
    DLLLOCAL static void assertNoDataLinks();
#endif

    // This function must only be called from QoreObject
    DLLLOCAL QoreValue evalMemberGate(QoreObject* self, const char* nme, ExceptionSink* xsink) const;

    //! A reconstructed source Program alone cannot establish ownership of an embedded class.
    DLLLOCAL bool declaredBy(const QoreProgram* pgm) const {
        return pgm && declaration_owner_known && spgm.load() == pgm;
    }

    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Returns the process-unique serial number of this private class instance; see instance_serial
    DLLLOCAL uint64_t getInstanceSerial() const {
        return instance_serial;
    }

    // get base class list to add virtual class indexes for private data
    DLLLOCAL BCSMList* getBCSMList() const {
        return scl ? &scl->sml : nullptr;
    }

    //! References the class for a Program that shares it, except for the values of its static variables
    /** The Program takes a reference to the values with varRef() if it shares them; see var_refs and data_refs
    */
    DLLLOCAL void pgmRef() const {
        refs.ROreference();
        data_refs.ROreference();
        const_refs.ROreference();
    }

    //! References the values of the static variables for a Program that shares the class, if they are still shared
    /** @return true if the reference was taken, false if the values have been released (var_refs is zero), in which
        case the Program does not share them
    */
    DLLLOCAL bool varRef() const {
        return var_refs.optRef();
    }

    //! Records that a copy of the class holds a reference in var_refs; see var_ref_wrappers
    //! Returns the lock of the short sections of the class data (qcrefs, var_ref_wrappers, cls_var_ref, kvmap, spgm)
    /** One of a fixed set of leaf locks that the classes share by address, which the fork handlers cover, so that a
        child created with fork() while another thread holds one can still construct objects of the class (qore#6732);
        the sections it guards take no other lock
    */
    DLLLOCAL std::mutex& dataLock() const {
        return qore_class_data_lock(this);
    }

    DLLLOCAL void addWrapperVarRef(const QoreClass& qc) {
        std::lock_guard<std::mutex> al(dataLock());
        var_ref_wrappers.insert(&qc);
    }

    //! Takes over the reference in var_refs that the given wrapper of the class holds, if any
    /** The caller (a class list entry, or the holder releasing the wrapper) becomes responsible for releasing it

        @return true if the wrapper held a reference
    */
    DLLLOCAL bool takeWrapperVarRef(const QoreClass& qc) {
        std::lock_guard<std::mutex> al(dataLock());
        if (&qc == cls) {
            bool rv = cls_var_ref;
            cls_var_ref = false;
            return rv;
        }
        return var_ref_wrappers.erase(&qc) > 0;
    }

    DLLLOCAL void ref() const {
        refs.ROreference();
    }

    //! Makes the class hold the constants and static variables of its parent classes for the Programs that share it
    /** A Program that shares the class reaches those of its parent classes at every level through it.  The class takes
        one reference to the data of each direct parent class when the first other Program takes it, and so does each
        parent class for its own ones, so that each class of a hierarchy is visited once, whatever the number of the
        Programs and of their classes.  The references to the constants are given back when the constants of the class
        are released, and the ones to the static variables when its static variables are.  The Program that declares the
        class has the parent classes as long as it has the class, so they do not live longer than without this.

        Not possible while the class can still get ancestors (ancestryFinal()), or if the data of a parent class has
        been released already: the entry of the class in the class list holds the references then (see
        QoreClassParentRefs).

        The caller holds a reference to the constants and one to the static variables of the class.

        @return true if the data of all parent classes that do not end with the process are held

        @throw std::bad_alloc the references taken until then are kept; the next call continues
    */
    DLLLOCAL bool holdParentData() const;

#ifdef DEBUG
    //! Returns true if each ancestor of the class is the class of one of its nodes or an ancestor of one of these
    /** holdParentData() relies on it; see there.  With the lock of the registry of ancestries
    */
    DLLLOCAL bool dbgParentsReachAncestors() const;
#endif

    //! Returns true if the class holds a reference to the constants of a parent class; see holdParentData()
    DLLLOCAL bool holdsParentConstants() const {
        // another thread can add nodes to a class whose ancestry is not final; such a class holds nothing
        if (scl && ancestryFinal()) {
            for (const BCNode* n : *scl) {
                if (n->holds_consts.load(std::memory_order_acquire)) {
                    return true;
                }
            }
        }
        return false;
    }

    //! Returns true for a static builtin class: its data, and that of its parent classes, ends with the process
    /** A class that a binary module has not added to a namespace yet can become the class of a Program: a module can add
        a subclass to a Program, from which other Programs import it, while the class itself still gets its base classes
        (qore#7614).  Its data ends with that Program then.  The class is marked as the Program's before it is published
        (see QoreNamespace::addSystemClass()), so the marks are read in the reverse order here.
    */
    DLLLOCAL bool endsWithProcess() const {
        return reachable.load(std::memory_order_acquire) && type_owner.isTypeOwnerSystem();
    }

    //! Runs \a release for the class, whose last reference to the constants was released, and then for each parent
    //! class whose last one this releases; see holdParentData()
    /** Not recursive, and allocates nothing.  The caller references the class, whose list of ancestors references the
        other ones.

        @param release called with each class without a lock; it can run code, and must not throw: the classes that are
        still in the list would keep their references to the data of their parent classes
    */
    template <typename F>
    DLLLOCAL void releaseConstantCascade(F release) {
        releaseDataCascade<F, &qore_class_private::const_refs, &BCNode::holds_consts,
            &qore_class_private::next_released_consts, &qore_class_private::released_consts_listed>(release);
    }

    //! As releaseConstantCascade(), for the static variables
    template <typename F>
    DLLLOCAL void releaseVariableCascade(F release) {
        releaseDataCascade<F, &qore_class_private::data_refs, &BCNode::holds_data,
            &qore_class_private::next_released_data, &qore_class_private::released_data_listed>(release);
    }

    //! Releases references to the constants and static variables of the class, but none to the class itself
    /** The caller makes sure that the class exists; see deref() for the arguments
    */
    DLLLOCAL void releaseDataRefs(bool ns_const, bool ns_vars, bool ns_data, ExceptionSink* xsink) {
        if (ns_const && const_refs.ROdereference()) {
            releaseConstantCascade([xsink](qore_class_private& qc) {
                // constants may not be empty when deleting an uninitialized user class
                if (!qc.constlist.empty()) {
                    qc.constlist.deleteAll(xsink);
                }
            });
        }
        // the values are released before the variables, as for deleteClassData(); exceptions raised by the
        // destructors are reported when each sink goes out of scope, unless the caller gives one
        if (ns_vars && var_refs.ROdereference()) {
            // the key-value data is released with the values, also for a class without static variables
            if (xsink) {
                releaseVarValues(xsink);
            } else {
                ExceptionSink local_xsink;
                releaseVarValues(&local_xsink);
            }
        }
        if (ns_data && data_refs.ROdereference()) {
            releaseVariableCascade([xsink](qore_class_private& qc) {
                if (qc.vars.empty()) {
                    return;
                }
                if (xsink) {
                    qc.vars.del(xsink);
                } else {
                    ExceptionSink local_xsink;
                    qc.vars.del(&local_xsink);
                }
            });
        }
    }

    //! Releases a reference to the class
    /** @param ns_const true if the holder releases its reference to the constants (const_refs)
        @param ns_vars true if the holder releases its reference to the values of the static variables (var_refs)
        @param ns_data true if the holder releases its reference to the static variables (data_refs), i.e. it has
        not deleted its class data with deleteClassData()
        @param in_del true if called from the destructor of the class object
        @param xsink if not nullptr, the sink for the exceptions of the release of the last references, which then
        allocates no sink: a caller that releases a class while an exception unwinds (qore#7841) makes it before

        @return true if the class was deleted
    */
    DLLLOCAL bool deref(bool ns_const, bool ns_vars, bool ns_data, bool in_del = false, ExceptionSink* xsink = nullptr) {
        releaseDataRefs(ns_const, ns_vars, ns_data, xsink);

        return refs.derefShared() ? false : derefLast(in_del);
    }

    //! Releases a reference that can be the last one, and the class if it is (see deref())
    /** Not inline, so that the release of a reference that is not the last one costs no more than before
        (issue #5790)

        @return true if it was the last reference
    */
    DLLLOCAL bool derefLast(bool in_del);

    //! References a specific QoreClass pointer (handle) along with the private data
    /** Every reference to a copied QoreClass wrapper (i.e. a handle that is not \c priv->cls) must be acquired
        with this call and released with derefClass(), otherwise the wrapper can be deleted while the pointer is
        still in use.  Holders that only reference the private data (qore_class_private::ref()) keep the class
        definition alive but not the wrapper itself.

        Untracked handles (no entry in qcrefs) are referenced in the private data only; this cannot happen for
        wrappers created by QoreClass::QoreClass(const QoreClass&), but is handled without corrupting memory in
        case a handle is acquired from an unknown source in a release build.
    */
    DLLLOCAL static void refClass(QoreClass& qc) {
        qore_class_private* priv = qc.priv;
        priv->ref();
        if (&qc != priv->cls) {
            std::lock_guard<std::mutex> al(priv->dataLock());
            qc_ref_map_t::iterator i = priv->qcrefs.find(&qc);
            // the handle must be registered; if not, only the private data is referenced
            assert(i != priv->qcrefs.end());
            if (i != priv->qcrefs.end()) {
                ++i->second;
            }
        }
    }

    //! Dereferences a specific QoreClass pointer (handle) along with the private data
    /** Deletes the wrapper when the last pointer reference is released; see refClass() for the pointer
        reference contract, and deref() for the other arguments.  A holder releasing a Program's references
        (\a ns_data) also releases the reference to the values that the wrapper itself still holds, if any (see
        takeWrapperVarRef()); \a ns_vars is a reference that the caller (a class list entry) took over; \a xsink as
        for deref().
    */
    DLLLOCAL static void derefClass(QoreClass& qc, bool ns_const, bool ns_vars, bool ns_data,
            ExceptionSink* xsink = nullptr) {
        qore_class_private* priv = qc.priv;
        if (ns_data && priv->takeWrapperVarRef(qc)) {
            assert(!ns_vars);
            ns_vars = true;
        }
        bool del = false;
        if (&qc != priv->cls) {
            std::lock_guard<std::mutex> al(priv->dataLock());
            qc_ref_map_t::iterator i = priv->qcrefs.find(&qc);
            // the handle must be registered; if not, only the private data reference is released, and the
            // wrapper is reclaimed with the private data (i.e. in deref() below)
            assert(i != priv->qcrefs.end());
            if (i != priv->qcrefs.end()) {
                assert(i->second);
                if (!--i->second) {
                    priv->qcrefs.erase(i);
                    qc.priv = nullptr;
                    del = true;
                    // a copy deleted with its last pointer reference releases the reference to the values that
                    // it still holds
                    if (priv->var_ref_wrappers.erase(&qc)) {
                        assert(!ns_vars);
                        ns_vars = true;
                    }
                }
            }
        }

        priv->deref(ns_const, ns_vars, ns_data, false, xsink);
        if (del) {
            delete &qc;
        }
    }

    //! Locks the registry of the data of classes while the abstract methods of a class can be completed (qore#7702)
    /** The abstract methods of a builtin class whose data are not final are completed once the data of its parent
        classes are (completeBuiltinData()): once the class is published, the completion builds them in a map of its
        own and swaps it with the class's map (ahm) under the lock of the registry of the data, before the data of the
        class are marked final (release).  A reader of the map of a class whose data are final (acquire) reads it
        without a lock; any other reader takes the lock, unless its thread holds it already (a completion, a
        resolution).  The lock is a leaf for a reader: no other lock is taken under it, no Qore or module code runs and
        no exception is raised while it is held.  Method lookups and calls do not read the map.

        The writers of the map that hold the lock are the completion and the resolution of a class that code in
        other threads can reach (the swaps of completeAbstractStaged() and resolveAbstractStaged()), the resolutions
        of a class that none can reach yet, the import copies (relinkCopiedData()) and the release of a class
        (dropDataLinks()).  The writers of the build of a builtin class do not take it: the addition of methods and
        abstract methods (addBuiltinMethod() -> AbstractMethodMap::addAbstractVariant() and overrideAbstractVariant()),
        the merge of the abstract methods of its parent classes (mergeAbstract(), when the class is finalized), its own
        resolution at its finalization (parseResolveAbstract()) and QoreClass::setRelaxedAbstractMatch().  A reader
        reached through a published subclass while the class is still built (a parse that checks the abstract methods
        of the subclass) is therefore not serialized with them: the class is not safe to use from other threads
        before it is finalized, the contract of the builtin classes whose base classes are still being added
        (QoreClass::initializeBuiltin(), qore#7703).
    */
    class AbstractReadGuard {
    public:
        DLLLOCAL explicit AbstractReadGuard(const qore_class_private& qc)
                : locked(!qc.dataFinal() && lockRegistry(qc)) {
        }

        DLLLOCAL ~AbstractReadGuard() {
            if (locked) {
                unlockRegistry();
            }
        }

        AbstractReadGuard(const AbstractReadGuard&) = delete;
        AbstractReadGuard& operator=(const AbstractReadGuard&) = delete;

    private:
        bool locked;

        //! takes the lock of the registry of the data unless the thread holds it; returns true if it took it
        DLLLOCAL static bool lockRegistry(const qore_class_private& qc);
        //! releases the lock taken by lockRegistry()
        DLLLOCAL static void unlockRegistry();
    };

    DLLLOCAL bool hasAbstract() const {
        AbstractReadGuard g(*this);
        return !ahm.empty();
    }

    //! returns true if the class has abstract variants of the given method that it does not implement
    /** A call of such a method whose variant is not a concrete variant resolved at parse time is resolved at run time
        by name on the class of the object, which can inherit the implementation of an abstract variant from another
        parent class than this one (issue #6161)
    */
    DLLLOCAL bool hasUnimplementedAbstractVariants(const char* mname) const {
        AbstractReadGuard g(*this);
        return ahm.find(mname) != ahm.end();
    }

    //! returns true if resolving the class's abstract methods can give it a method of the name that it does not have
    //! yet (qore#7411)
    /** The abstract methods of the classes are resolved once all the code of the parse is initialized; then a class
        that has an abstract variant of the name that a parent class implements gets a method of its own of the name,
        which has the variants of all its parent classes and hides their methods of the name (AbstractMethodMap::
        parseInit()).  Before, a parse-time lookup finds the method of the first parent class that has one, so a call
        of the method of such a class is bound once the abstract methods are resolved
        (qore_root_ns_private::parseDeferMethodBind()), so that it calls the method that it calls at run time.
    */
    DLLLOCAL bool parseAbstractMethodPending(const char* mname) const;

    //! returns true if the code of the class context \a class_ctx calls its own method \a m first, before the method of
    //! the name of the class of the object (qore#7440)
    /** As the lookups do at run time (runtimeFindCommittedMethodForEval()) and parseFindAnyMethod() at parse time: a
        private:internal method of the class context, or one of its normal methods with private:internal variants
        that is not abstract; the method that such a call calls does not depend on the abstract methods of the class
        of the object, so the call is not bound once they are resolved (parseAbstractMethodPending())
    */
    DLLLOCAL static bool parseCalledAsOwnMethod(const QoreMethod& m, const qore_class_private* class_ctx);

    //! returns true if the class inherits the class context \a class_ctx (another class)
    /** The code of a class calls its own method of a name with private:internal variants first only on an object of
        a class that inherits it, as its private:internal variants are those of its objects; on an object of another
        class (a parent class of the class context, whose private declarations it can access), the method of the
        object's class is called (qore#7440)
    */
    DLLLOCAL bool inheritsClassContext(const qore_class_private& class_ctx) const {
        // the access of the path, raised by the search
        ClassAccess access = Public;
        return scl && scl->inAccessHierarchy(class_ctx, access);
    }

    //! The shared declaration or one of its descendants can receive the lexical internal method.
    DLLLOCAL QORE_INTERN_COLD QORE_INTERN_NOINLINE bool runtimeCallsOwnMethod(const QoreMethod& m,
            const qore_class_private& class_ctx) const;

    //! A lexical method of a derived class can be called through a parent-typed receiver only when
    //! the actual object belongs to the declaring class.
    DLLLOCAL static bool parseNeedsReceiverDispatch(const QoreClass& receiver, const QoreMethod* method);

    //! returns the type of a call of the method \a mname before it is bound, for a class for which
    //! parseAbstractMethodPending() is true (qore#7411)
    /** The method that resolving the abstract methods gives the class has the variants of the methods of the name of
        its parent classes: the type is the return type of the variant that each parent class's method selects for the
        arguments when they all have the same, otherwise nullptr (a type known only once the call is bound)
    */
    DLLLOCAL const QoreTypeInfo* parseAbstractMethodPendingReturnType(const char* mname, const type_vec_t& arg_types,
            const qore_class_private* class_ctx) const;

    //! records a public member declaration in the class: the class then declares its members (see
    //! hasPublicMembersInHierarchy())
    DLLLOCAL void parseSetPublicMemberDeclaration() {
        pending_has_public_memdecl = true;
        if (!has_new_user_changes) {
            has_new_user_changes = true;
        }
    }

    DLLLOCAL int runtimeCheckInstantiateClass(ExceptionSink* xsink) const {
        // the abstract methods of a class whose data are not final are read under the lock of the registry of the
        // data, and the exception is raised without it (qore#7702)
        if (!dataFinal()) {
            return runtimeCheckInstantiateClassNotFinal(xsink);
        }
        return ahm.runtimeCheckInstantiateClass(name.c_str(), xsink);
    }

    //! runtimeCheckInstantiateClass() for a class whose data are not final (qore#7702)
    DLLLOCAL int runtimeCheckInstantiateClassNotFinal(ExceptionSink* xsink) const;

    DLLLOCAL void parseCheckAbstractNew(const QoreProgramLocation* loc) const;

    DLLLOCAL void parseDoCheckAbstractNew(const QoreProgramLocation* loc) const;

    DLLLOCAL void setNamespace(qore_ns_private* n) {
        std::lock_guard<std::mutex> al(dataLock());
        assert(!decl_ns.load(std::memory_order_relaxed));
        setNamespaceIntern(n);
    }

    // returns true if the namespace was assigned
    DLLLOCAL bool setNamespaceConditional(qore_ns_private* n) {
        std::lock_guard<std::mutex> al(dataLock());
        // only assign the namespace if it hasn't already been assigned
        if (decl_ns.load(std::memory_order_relaxed)) {
            return false;
        }
        setNamespaceIntern(n);
        return true;
    }

    // used when assimilating a namespace at parse time
    DLLLOCAL void updateNamespace(qore_ns_private* n) {
        std::lock_guard<std::mutex> al(dataLock());
        assert(decl_ns.load(std::memory_order_relaxed));
        assert(decl_ns.load(std::memory_order_relaxed) != n);
        setNamespaceIntern(n);
    }

    //! Moves the class of \a qc to the namespace \a n that its namespace is merged into, unless \a qc is a copy that
    //! shares the data of a class declared in another namespace (qore#8592)
    /** Only the namespace that declared the class holds the wrapper that created it (cls); a copy (an imported class,
        or a class of a copy of a namespace) leaves the class in the namespace that declared it, which clears it when
        it is destroyed (QoreClassList::namespaceDeleted()): the namespace that a copy is merged into belongs to
        another Program, which can be deleted before the class
    */
    DLLLOCAL static void move_namespace(QoreClass& qc, qore_ns_private& n) {
        qore_class_private* p = get(qc);
        if (&qc == p->cls) {
            p->updateNamespace(&n);
        }
    }

    //! Called when the namespace tree of the class has been attached to another namespace
    //! (qore_ns_private::addCommitNamespaceIntern()): the Program that owns it is looked up again (qore#8155)
    DLLLOCAL void namespaceOwnerChanged() {
        std::lock_guard<std::mutex> al(dataLock());
        resetNamespaceOwnerIntern();
        if (const qore_ns_private* n = decl_ns.load(std::memory_order_relaxed)) {
            recordNamespaceInfoIntern(n);
        }
    }

    //! Returns true and copies the stored namespace path (without leading "::") if recorded; guarded by dataLock()
    //! (qore#8784)
    DLLLOCAL bool getStoredNamespacePath(std::string& out_path) const {
        std::lock_guard<std::mutex> al(dataLock());
        if (!has_decl_ns_info) {
            return false;
        }
        out_path = decl_ns_path;
        return true;
    }

    //! Returns true and writes the namespace path (without leading "::") and export visibility, reading the live
    //! namespace if present or the stored values after namespaceDeleted() (qore#8784)
    DLLLOCAL bool getNamespaceInfo(std::string& out_path, bool& visible) const;

    //! Returns the stored export visibility of the declaring namespace (true if never in a namespace) (qore#8784)
    DLLLOCAL bool isNamespaceVisible() const {
        std::lock_guard<std::mutex> al(dataLock());
        return has_decl_ns_info ? decl_ns_visible : true;
    }

    //! Returns the namespace that declared the class, or nullptr, for code that keeps it alive
    /** The parser, which holds the parse lock of the Program that owns the namespace, or code that runs in that
        Program; any other code uses enterNamespace() (qore#8155)
    */
    DLLLOCAL qore_ns_private* getDeclaringNamespace() const {
        return decl_ns.load(std::memory_order_acquire);
    }

    //! Returns true if the class has a namespace; the namespace is not dereferenced
    DLLLOCAL bool hasNamespace() const {
        return decl_ns.load(std::memory_order_acquire);
    }

    //! Returns true and the Program that owns the namespace of the class, with its ID, if a Program owns it
    /** The namespace is not dereferenced: the Program is looked up once, under dataLock(), and cached for the class
        (qore#8155).  Returns false if the class has no namespace or one that no Program owns: the static system
        namespace, a module's namespace, or one that is not attached to a root namespace.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool getNamespaceOwner(QoreProgram*& p, qore_program_id_t& id) const {
        // ns_pgm is stored last when the owner is cached and cleared first when the cache is reset: if it is set, the
        // owner is cached, with its ID
        if ((p = ns_pgm.load(std::memory_order_acquire))) {
            id = ns_pgm_id.load(std::memory_order_relaxed);
            return true;
        }
        if (ns_owner_state.load(std::memory_order_acquire) == NSO_UNOWNED || !decl_ns.load(std::memory_order_acquire)) {
            return false;
        }
        return getNamespaceOwnerSlow(p, id);
    }

    //! Returns the Program that owns the namespace of the class, or nullptr if it has none or if no Program owns it
    /** The namespace is not dereferenced, as it can be destroyed in another thread meanwhile (see getNamespaceOwner());
        the Program is not referenced
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreProgram* getNamespaceProgram() const {
        // the cached state is reset before the namespace is cleared or replaced: a cached owner is that of the
        // namespace of the class, or of the namespace that it had when it was read
        if (QoreProgram* p = ns_pgm.load(std::memory_order_acquire)) {
            return p;
        }
        if (ns_owner_state.load(std::memory_order_acquire) == NSO_UNOWNED || !decl_ns.load(std::memory_order_acquire)) {
            return nullptr;
        }
        QoreProgram* p;
        qore_program_id_t id;
        return getNamespaceOwnerSlow(p, id) ? p : nullptr;
    }

    //! Returns the namespace that declared the class, which the caller can dereference while \a h is in scope, or
    //! nullptr if it has none or if the Program that owns it has been deleted
    /** A Program destroys its namespaces only once no thread is in it (qore_program_private::del()), so nothing is
        taken here if the Program that owns the namespace is \a entered, which the caller is in already, or the
        current Program; a module Program still takes the runtime namespace lock (delUser() Phase 2 destroys its
        root namespace before qore_release_module_program_pins() clears module lifetime). A namespace that no Program owns is not destroyed by the
        teardown of a Program (qore#8155).

        Called by the code that takes the read lock of the runtime namespace of the namespace's root namespace with
        QoreNamespaceEntry::lockRootOf(): a thread outside the Program that owns the namespace takes a reference to that
        lock here, under the lock of the class, and then the read lock (waiting for a writer, as a reader in the
        Program does), and so keeps the root namespace from being destroyed (see QoreRuntimeNamespaceLock); the code
        that only needs the namespace's path or wrapper uses withNamespaceLocked()
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE qore_ns_private* enterNamespace(QoreNamespaceEntry& h,
            const QoreProgram* entered = nullptr) const {
        qore_ns_private* n = decl_ns.load(std::memory_order_acquire);
        if (!n) {
            return nullptr;
        }
        // a Program that the caller is in does not destroy its namespaces, and a namespace that no Program owns is not
        // destroyed by the teardown of a Program
        // the cached owner and state are those of n or of a later namespace (they are reset before the namespace is
        // changed), and a class can be moved to another namespace of the same Program while it runs (updateNamespace()
        // in a runtime merge): the namespace is read again, so that n is the namespace that they describe
        if (const QoreProgram* p = ns_pgm.load(std::memory_order_acquire)) {
            if (isEnteredProgram(p, entered) && decl_ns.load(std::memory_order_acquire) == n) {
                return n;
            }
        } else if (ns_owner_state.load(std::memory_order_acquire) == NSO_UNOWNED
                && decl_ns.load(std::memory_order_acquire) == n) {
            return n;
        }
        return enterNamespaceSlow(h);
    }

    //! Returns true if \a p is \a entered, which the caller is in, or the current Program of the thread
    /** The ID of the Program is not compared: while the class has a namespace that \a p owns, \a p is that Program,
        as a Program clears the namespaces of its classes before it is freed (see enterNamespace()).  Uses
        qore_thread_current_program_if_any() so a foreign thread without ThreadData falls through to
        enterNamespaceSlow() instead of crashing in ::getProgram() (qore#8837, qore#8995).
    */
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE bool isEnteredProgram(const QoreProgram* p, const QoreProgram* entered) {
        return p == entered || p == qore_thread_current_program_if_any();
    }

    //! Calls \a f with the namespace that declared the class, if any, under dataLock(), which namespaceDeleted() takes
    //! before the namespace is destroyed; for code that needs only the namespace's path or wrapper, without the
    //! runtime namespace lock of enterNamespace() (qore#8155)
    /** \a f takes no lock
    */
    template <typename F>
    DLLLOCAL void withNamespaceLocked(F f) const {
        std::lock_guard<std::mutex> al(dataLock());
        if (const qore_ns_private* n = decl_ns.load(std::memory_order_relaxed)) {
            f(*n);
        }
    }

    //! Invalidates the parent-namespace back-pointer when that namespace is destroyed
    /** Called from qore_ns_private::purge() for every class in the namespace's class list before the
        list drops its references.  Classes that survive the namespace (still referenced by a live
        object, type info, etc.) would otherwise keep a dangling pointer that later dereferences
        freed memory; see QoreClass::getProgram() and qore_class_private::getMethodForEval().

        @param n the namespace being destroyed; the back-pointer is only cleared if it points at it,
        since a class copied into another namespace keeps pointing at the namespace that declared it
    */
    DLLLOCAL void namespaceDeleted(const qore_ns_private* n) {
        // under the lock under which the readers look up the Program that owns the namespace, which they cache (see
        // getNamespaceOwnerSlow()): the namespace is not destroyed until it is released
        qore_decl_ns_clear_lock(dataLock(), name.c_str());
        std::lock_guard<std::mutex> al(dataLock(), std::adopt_lock);
        if (n && decl_ns.load(std::memory_order_relaxed) == n) {
            // refresh visibility (bool only, no allocation) before clearing decl_ns (qore#8784)
            updateNamespaceVisibilityOnDeleteIntern(n);
            // set first, as the readers test (hasNamespace() || !ns_deleted) and (!hasNamespace() && ns_deleted)
            // (qore#8155)
            ns_deleted = true;
            resetNamespaceOwnerIntern();
            decl_ns.store(nullptr, std::memory_order_release);
        }
    }

    //! Returns true if the namespace that declared this class has been destroyed
    DLLLOCAL bool namespaceIsDeleted() const {
        return ns_deleted.load(std::memory_order_relaxed);
    }

    //! Returns true if the Program that owned the class through its namespace has been deleted: the class has no
    //! source Program, was not released by one, and the namespace that declared it has been destroyed with the
    //! namespace tree of that Program; its static methods are not found, none of its methods is callable
    //! (runtimeHasCallableMethod()) and its code does not run (qore#8592)
    DLLLOCAL bool ownerDeleted() const {
        return !spgm.load() && !released_spgm_id.load() && !hasNamespace() && namespaceIsDeleted();
    }

    //! resolves the copies of the base classes and of the classes in the method lists after all namespaces and classes
    //! of a Program have been copied
    /** The copies of the base classes are resolved first, then the base classes and the list of ancestors of this
        class are changed, and the classes replaced are released.

        The ancestry of the class and of the copies of its base classes must be final (checked by the caller with
        checkResolveCopy()): a copy is then registered with no parent class in the registry of ancestries, and no
        other thread completes its ancestry while it is resolved (qore#7704).
    */
    DLLLOCAL void resolveCopy();

    //! checks that the copy can be resolved with resolveCopy(); raises \c CLASS-COPY-ERROR and returns -1 if not
    /** A copy whose ancestry is not final, or one of the copies of its base classes, which resolveCopy() resolves with
        it, cannot be resolved (qore#7704): the copy of a class whose parent class A is not complete yet is registered
        with A, the class of the source Program, while its resolution repoints its base classes to the copy A' of A,
        which was copied before A got its later base classes; so it would be rebuilt from A' when the ancestry of A is
        complete, without the later ancestors of A, and A' itself, a copy of a class that was not closed, never
        closes.  The classes must then be copied again once their ancestries are complete.

        @return 0 if the copy can be resolved, -1 if \c CLASS-COPY-ERROR was raised
    */
    DLLLOCAL int checkResolveCopy(ExceptionSink* xsink) const;

    DLLLOCAL void setUserData(const void* n_ptr) {
        assert(!ptr);
        ptr = n_ptr;
    }

    DLLLOCAL const void* getUserData() const {
        return ptr;
    }

    DLLLOCAL void setManagedUserData(AbstractQoreClassUserData* n_mud) {
        assert(!mud);
        mud = n_mud;
    }

    DLLLOCAL AbstractQoreClassUserData* getManagedUserData() const {
        return mud;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo(const std::vector<const QoreTypeInfo*>& args,
            bool or_nothing = false) const {
        return qore_get_parameterized_class_type(cls, args, or_nothing);
    }

    DLLLOCAL const QoreTypeInfo* getOrNothingTypeInfo() const {
        return orNothingTypeInfo;
    }

    DLLLOCAL bool hasTypeParams() const {
        return !type_params.empty();
    }

    DLLLOCAL size_t getTypeParamCount() const {
        return type_params.size();
    }

    DLLLOCAL const char* getTypeParamName(size_t index) const {
        return index < type_params.size() ? type_params[index].name.c_str() : nullptr;
    }

    DLLLOCAL const char* getTypeParamDefaultType(size_t index) const {
        return index < type_params.size() ? type_params[index].getDefaultType() : nullptr;
    }

    DLLLOCAL const char* getTypeParamBoundType(size_t index) const {
        return index < type_params.size() ? type_params[index].getBoundType() : nullptr;
    }

    //! Returns the resolved bound of a type parameter (see initializeIntern()), or nullptr if it has none
    DLLLOCAL const QoreTypeInfo* getTypeParamBoundTypeInfo(size_t index) const {
        return index < type_param_bound_types.size() ? type_param_bound_types[index] : nullptr;
    }

    //! Returns the resolved default of a type parameter (see initializeIntern()), or nullptr if it has none
    DLLLOCAL const QoreTypeInfo* getTypeParamDefaultTypeInfo(size_t index) const {
        return index < type_param_default_types.size() ? type_param_default_types[index] : nullptr;
    }

    //! Resolves the default of a type parameter of a class that was not initialized from source (a class loaded
    //! from compiled code) in the class's own Program, or returns nullptr if it has none or it cannot be resolved
    DLLLOCAL const QoreTypeInfo* runtimeResolveTypeParamDefault(size_t index) const;

    DLLLOCAL size_t getTypeParamRequiredCount() const {
        for (size_t i = 0, e = type_params.size(); i < e; ++i) {
            if (type_params[i].hasDefault()) {
                return i;
            }
        }
        return type_params.size();
    }

    DLLLOCAL bool rawAcceptsParameterized() const {
        return raw_accepts_parameterized;
    }

    DLLLOCAL bool rawConstructionDefaultsToAuto() const {
        return raw_construction_defaults_to_auto;
    }

    DLLLOCAL void addTypeParam(const char* name, const char* default_type = nullptr) {
        type_params.emplace_back(name, default_type);
    }

    DLLLOCAL void addTypeParam(const char* name, const char* default_type, const char* bound_type) {
        type_params.emplace_back(name, default_type, bound_type);
    }

    DLLLOCAL void setLegacyRawGenericCompatibility(bool accepts_parameterized, bool construction_defaults_to_auto) {
        raw_accepts_parameterized = accepts_parameterized;
        raw_construction_defaults_to_auto = construction_defaults_to_auto;
    }

    DLLLOCAL void addParameterizedVirtualBase(const QoreTypeInfo* type_info) {
        parameterized_vparents.push_back(type_info);
    }

    //! Returns the specialization of the generic class \a target_base that \a source inherits
    /** @param source a specialization of this class
        @param target_base a generic class
        @param match_class_type compare completed class signatures for type compatibility across Programs

        @return \a source if this class is \a target_base, else the specialization of \a target_base that this class
        inherits, directly or through other classes (generic or not), with the type arguments of \a source substituted
        for the type parameters of this class, or nullptr if this class does not inherit \a target_base
    */
    DLLLOCAL const QoreTypeInfo* getParameterizedBaseTypeInfo(const QoreParameterizedClassTypeInfo* source,
            const QoreClass* target_base, bool match_class_type = false) const;

    //! Returns the specialization of the generic class \a target_base that this class inherits
    /** As getParameterizedBaseTypeInfo() for this class as it is: a class without type parameters, a generic class
        that defaults to a value-erased instance for raw use as that instance (also returned for \a target_base itself
        with \a allow_raw_self), or else a generic class with its own type parameters in the result
    */
    DLLLOCAL const QoreTypeInfo* getConcreteParameterizedBaseTypeInfo(const QoreClass* target_base,
        bool allow_raw_self = true, bool match_class_type = false) const;

    //! Returns the type of the specialization of the direct parent class \a parent that this class inherits
    /** @return the type with the type parameters of this class; for a generic class that defaults to a value-erased
        instance for raw use inherited without type arguments, that instance (\a parent with auto for each type
        parameter); nullptr if \a parent is not generic or there is no specialization of it recorded (a parse error)
    */
    DLLLOCAL const QoreTypeInfo* getParameterizedParentTypeInfo(const QoreClass& parent) const;

    //! Finds the specialization of \a target_base that this class inherits through its parent classes
    /** @param source this class with type arguments, substituted in the specializations of the parent classes, or
        nullptr for none
        @param target_base a generic class
    */
    DLLLOCAL const QoreTypeInfo* findParameterizedBaseTypeInfo(const QoreParameterizedClassTypeInfo* source,
            const QoreClass* target_base, bool match_class_type = false) const;

    //! Returns the receiver of a call of the static method \a m of a class without type parameters
    /** The method of a class without type parameters that declares a method of the same name as one of a generic
        parent class (HX inherits G<float> and declares a static method id() as G<T> does) has the variants of the
        generic class's method too, whose type parameters are those of the specialization that the class inherits
        wherever the method is called from: the receiver is the class, which binds them (qore#6448)

        @return the class's type, or nullptr if the method has no variants of a generic class
    */
    DLLLOCAL static const QoreTypeInfo* getInheritedStaticCallReceiverTypeInfo(const QoreMethod& m);

    //! Returns the receiver of a call through this class of the static method \a m of a generic parent class
    /** A class without type parameters that inherits a specialization of a generic class (H inherits G<float>) calls
        the static methods of the generic class with its type parameters bound to the type arguments of the
        specialization: H::m() is G<float>::m().  Returns nullptr if \a m is not a method of a generic class or this
        class has type parameters of its own (qore#6186); for a method of a class without type parameters that has
        variants of a generic class, see getInheritedStaticCallReceiverTypeInfo().
    */
    DLLLOCAL const QoreTypeInfo* getStaticCallReceiverTypeInfo(const QoreMethod& m) const;

    //! Returns the receiver of a call of the static method \a m without type arguments of its class at parse time
    /** @param m the static method called
        @param scope_cls the class that the call names (C::m(), \\C::m()), or nullptr for an implicit call (m())
        @param class_ctx the class whose code makes the call, if any
        @param current_receiver set to true if the call's receiver is that of the running instantiation of the code
        making it: a call in the code of a generic class of a static method of the class or of a parent class
        (G::m() or m() in G<T> or in K<X> inherits G<list<X>>); the call does not infer the type arguments of the
        method's class from its arguments then

        @return the receiver of the call: the specialization of the method's generic class that the class named, or
        else the class of the code making the call, inherits (H::m() and G::m() in a method of H for H inherits
        G<float> is G<float>::m()); with \a current_receiver, the method's class with the type parameters of the
        generic class making the call (G<T> or G<list<X>>), which the call substitutes with those of the running
        instantiation (G<float>); nullptr if there is none, and the type arguments are then inferred from the
        arguments, unless \a current_receiver is set (qore#6186)
    */
    DLLLOCAL static const QoreTypeInfo* parseGetStaticCallReceiverTypeInfo(const QoreMethod& m,
            const QoreClass* scope_cls, const qore_class_private* class_ctx, bool& current_receiver);

    DLLLOCAL bool runtimeIsPrivateMemberIntern(const char* str, bool toplevel) const;

    //! Returns true if the class hierarchy declares no member that is non-public for code outside it and no
    //! private:internal member; cached once the class can get no more members (#7048)
    /** This covers the members that the class and its parents declare: a caller must also check that the object holds
        no internal data, as a child class's method can store its private:internal members on an object of this class
    */
    DLLLOCAL bool runtimeAllMembersPublic() const {
        int8_t cached = runtime_all_members_public.load(std::memory_order_acquire);
        return cached >= 0 ? cached : runtimeFindAllMembersPublic();
    }

    //! determines the result of runtimeAllMembersPublic() and caches it if the class can get no more members
    DLLLOCAL bool runtimeFindAllMembersPublic() const;

    //! a member that a class context has a storage of in the internal data of an object of this class (qore#7180)
    struct ContextStorageMember {
        //! the member's name, owned by the member map of a class of the hierarchy
        const char* key;
        //! the class whose internal data of an object holds the member's value
        const qore_class_private* storage;
    };

    typedef std::vector<ContextStorageMember> context_storage_list_t;

    //! returns the declared members that a class context has a storage of in the internal data of an object of this
    //! class, in the order of their declaration (qore#7180)
    /** this = the object's class; \a storage_ctx must be this class or a class that it inherits, so that it lives as
        long as this class does.  A member is listed if the class context can use it on an object of this class and
        its value is not held in the object's data hash: whether the object holds a value in that storage is for the
        caller to check.

        The list is built once for each class context, when no member can be added to the hierarchy of the class any
        more, and then read without a lock; before that it is built in \a tmp at each call.

        @param storage_ctx the class context
        @param tmp the list built when the result cannot be cached
        @return the list, valid as long as \a tmp and this class
    */
    DLLLOCAL const context_storage_list_t& runtimeGetContextStorageMembers(const qore_class_private* storage_ctx,
            context_storage_list_t& tmp) const;

    //! builds the list of runtimeGetContextStorageMembers()
    DLLLOCAL void runtimeBuildContextStorageMembers(const qore_class_private* storage_ctx,
            context_storage_list_t& out) const;

    //! returns true if the members of the hierarchy of the class cannot change any more
    DLLLOCAL bool runtimeHierarchyMembersFinal() const;

    DLLLOCAL void parseImportMembers(qore_class_private& qc, ClassAccess access) {
        parseImportMembers(qc, access, members);
    }

    //! imports the members of the parent class \a qc into the member map \a target of this class (the class's own,
    //! or the map in which its members are built again, see rebuildBuiltinMembers())
    DLLLOCAL void parseImportMembers(qore_class_private& qc, ClassAccess access, QoreMemberMap& target);

    //! the name of the gate method of the kind
    DLLLOCAL static const char* gateName(QoreGateKind kind) {
        switch (kind) {
            case QGK_METHOD_GATE: return "methodGate";
            case QGK_MEMBER_GATE: return "memberGate";
            case QGK_MEMBER_NOTIFICATION: return "memberNotification";
            default: break;
        }
        assert(false);
        return "";
    }

    //! the pointer to the gate method of the kind that the class uses (its own or an inherited one)
    DLLLOCAL const QoreMethod*& gateRef(QoreGateKind kind) {
        switch (kind) {
            case QGK_METHOD_GATE: return methodGate;
            case QGK_MEMBER_GATE: return memberGate;
            default: break;
        }
        assert(kind == QGK_MEMBER_NOTIFICATION);
        return memberNotification;
    }

    //! returns true if the class declares a gate method of the kind, also an abstract one or one not yet committed
    DLLLOCAL bool parseHasOwnGate(QoreGateKind kind) const {
        const char* gname = gateName(kind);
        if (hm.find(gname) != hm.end()) {
            return true;
        }
        AbstractReadGuard g(*this);
        return ahm.find(gname) != ahm.end();
    }

    //! returns the user-defined gate method of the kind that the subclasses of the class inherit, if any (qore#9375)
    /** The class's own gate, unless it is private:internal, otherwise the gate that its subclasses inherit from its
        parent classes (\a parent_gates), as the method resolution of a subclass finds a method of the name
    */
    DLLLOCAL const QoreMethod* getInheritableGate(QoreGateKind kind) const;

    DLLLOCAL bool parseHasMemberGate() const {
        if (memberGate || hm.find("memberGate") != hm.end()) {
            return true;
        }
        AbstractReadGuard g(*this);
        return ahm.find("memberGate") != ahm.end();
    }

    DLLLOCAL bool parseHasMethodGate() const {
        if (methodGate || hm.find("methodGate") != hm.end()) {
            return true;
        }
        AbstractReadGuard g(*this);
        return ahm.find("methodGate") != ahm.end();
    }

    DLLLOCAL const QoreMethod* parseGetMethodGate() const {
        if (methodGate) {
            return methodGate;
        }
        hm_method_t::const_iterator i = hm.find("methodGate");
        return i != hm.end() ? i->second : nullptr;
    }

    // checks for all special methods except constructor & destructor
    DLLLOCAL bool checkAssignSpecialIntern(const QoreMethod* m) {
        // set quick pointers
        if (!methodGate && !strcmp(m->getName(), "methodGate")) {
            methodGate = m;
            return true;
        }

        if (!memberGate && !strcmp(m->getName(), "memberGate")) {
            memberGate = m;
            //printd(5, "qore_class_private::checkAssignSpecialIntern() this: %p got %s::%s()\n", this, name.c_str(), m->getName());
            return true;
        }

        if (!memberNotification && !strcmp(m->getName(), "memberNotification")) {
            memberNotification = m;
            return true;
        }

        return false;
    }

    // checks for all special methods except constructor, destructor, and copy
    DLLLOCAL bool checkSpecialStaticIntern(const char* mname) {
        // set quick pointers
        if ((!methodGate && !strcmp(mname, "methodGate"))
            || (!memberGate && !strcmp(mname, "memberGate"))
            || (!memberNotification && !strcmp(mname, "memberNotification")))
            return true;
        return false;
    }

    // checks for all special methods
    DLLLOCAL bool checkSpecial(const char* mname) {
        // set quick pointers
        if ((!methodGate && !strcmp(mname, "methodGate"))
            || (!memberGate && !strcmp(mname, "memberGate"))
            || (!memberNotification && !strcmp(mname, "memberNotification"))
            || (!constructor && !strcmp(mname, "constructor"))
            || (!destructor && !strcmp(mname, "destructor"))
            || (!copyMethod && !strcmp(mname, "copy")))
            return true;
        return false;
    }

    // checks for all special methods
    DLLLOCAL bool checkAssignSpecial(const QoreMethod* m) {
        // set quick pointers
        if (!constructor && !strcmp(m->getName(), "constructor")) {
            constructor = m;
            return true;
        }

        if (!destructor && !strcmp(m->getName(), "destructor")) {
            destructor = m;
            return true;
        }

        if (!copyMethod && !strcmp(m->getName(), "copy")) {
            copyMethod = m;
            return true;
        }

        return checkAssignSpecialIntern(m);
    }

    // merge abstract variants from base classes to child class
    DLLLOCAL void mergeAbstract();

    // returns -1 if a recursive inheritance list was found, 0 if not
    DLLLOCAL int initializeIntern();
    DLLLOCAL int initializeHierarchy(qcp_set_t& qcp_set);
    DLLLOCAL void updateInternalInheritanceFlag();
    DLLLOCAL int initializeMembers();
    DLLLOCAL int initialize();

    DLLLOCAL int parseInitPartial();
    DLLLOCAL int parseInitPartialIntern();

    DLLLOCAL int parseInitConstants();

    //! The receiver's name for a member diagnostic, qualified when another declaration shares its name.
    DLLLOCAL const char* memberDiagnosticName() const;

    DLLLOCAL static void raiseCastError(ExceptionSink* xsink, const QoreClass& actual, const QoreClass& expected,
        bool private_access);

    //! Keep the leading :: on a root class, where it distinguishes the path from the short name.
    DLLLOCAL static const char* diagnosticPath(const QoreClass& cls) {
        const char* path = cls.getPath();
        return !strncmp(path, "::", 2) && strstr(path + 2, "::") ? path + 2 : path;
    }

    DLLLOCAL int parseCheckMemberAccess(const QoreProgramLocation* loc, const char* mem,
            const QoreTypeInfo*& memberTypeInfo, int pflag) const {
        const_cast<qore_class_private*>(this)->parseInitPartial();
        // the members of the base classes must be imported to check the access of a member reached through more than
        // one of them (issue #6640): parseInit() can initialize the class partially without them
        const_cast<qore_class_private*>(this)->initializeMembers();

        const qore_class_private* qc = nullptr;
        ClassAccess access;
        const QoreMemberInfo* omi = parseFindMember(mem, qc, access);

        if (!omi) {
            if (member_write_gate || parseHasMemberGate()) {
                memberTypeInfo = autoTypeInfo;
            }
            int rc = 0;
            if ((pflag & PF_FOR_ASSIGNMENT) ? !member_write_gate : !parseHasMemberGate()) {
                // one error for one access: an undeclared member with the name of a method of the class is the
                // method without its call (issue #2967), in every mode; in a class that declares its members, an
                // undeclared member is an illegal access whatever the parse options; otherwise it is an error only if
                // types are required
                qore_class_private* self = const_cast<qore_class_private*>(this);
                if (self->parseFindNormalMethodIntern(mem, this) || self->parseFindStaticMethodIntern(mem, this)) {
                    parse_error(*loc, "member '%s' of class '%s' is not declared, and '%s' is a method of the class: "
                        "a method is called with an argument list, as in %s()", mem, memberDiagnosticName(), mem, mem);
                    rc = -1;
                } else if (parseHasPublicMembersInHierarchy()) {
                    parse_error(*loc, "illegal access to unknown member '%s' in class '%s' which has a public " \
                        "member list (or inherited public member list)", mem, memberDiagnosticName());
                    rc = -1;
                } else if (parse_check_parse_option(PO_REQUIRE_TYPES)) {
                    parse_error(*loc, "member '%s' of class '%s' referenced has no type information because it was " \
                        "not declared in a public or private member list, but parse options require type " \
                        "information for all declarations",
                        mem, memberDiagnosticName());
                    rc = -1;
                }
            }
            return rc;
        }

        memberTypeInfo = omi->getTypeInfo();

        // only raise a parse error for illegal access to private members if there is not memberGate function; a member
        // inherited through a class inherited with private:internal only in this class or a class that it inherits
        // (issue #6640)
        // a class on the private:internal path to the member has the storage of the member in the objects of this
        // class and uses it on them, as at run time (issue #6800)
        // a private:internal member declared in this class is used only by the class itself and by the classes on the
        // private:internal path that have its storage (getClassContext() above): a subclass that reads it through
        // a variable of this class's type is refused as it is through a variable of its own type (issue #7258)
        if ((access > Public) && !parseHasMemberGate() && !omi->getClassContext(parse_get_class_priv())
                && (!parseCheckPrivateClassAccess() || !parseCheckInheritedInternalMemberAccess(omi, qc, access)
                    || !parseCheckPrivateMemberAccess(qc, access)
                    || (access == Internal && omi->local() && qc == this))) {
            memberTypeInfo = nullptr;
            parse_error(*loc, "illegal access to private member '%s' of class '%s'", mem, memberDiagnosticName());
            return -1;
        }
        // a class that sandboxed code declared cannot use the private members of a class that trusted code declared
        // (qore#6843)
        if ((access > Public) && !parseHasMemberGate() && omi->declaredNonPublic()
                && parseCheckSandboxPrivateAccess(loc, omi->getClass(), parse_get_class_priv(), "member", mem)) {
            memberTypeInfo = nullptr;
            return -1;
        }
        // a member that this class reaches only through a base class that one of its base classes inherits with
        // private:internal (access Inaccessible) cannot be used in this class, only by the classes of that path
        // (issue #6669)
        if (access == Inaccessible && !parseHasMemberGate() && parse_get_class_priv() == this) {
            memberTypeInfo = nullptr;
            parse_error(*loc, "illegal access to member '%s' of class '%s', which class '%s' inherits through a "
                "class inherited with private:internal", mem, qc->memberDiagnosticName(), memberDiagnosticName());
            return -1;
        }
        return 0;
    }

    DLLLOCAL int parseResolveInternalMemberAccess(const char* mem, const QoreTypeInfo*& memberTypeInfo) const {
        const_cast<qore_class_private*>(this)->parseInitPartial();
        // the members of the base classes must be imported, so that a member that this class cannot access is found
        // with its access in this class (issue #6667): parseInit() can initialize the class partially without them
        const_cast<qore_class_private*>(this)->initializeMembers();

        const qore_class_private* qc = nullptr;
        ClassAccess access;
        const QoreMemberInfo* omi = parseFindMember(mem, qc, access);
        // a member that the class cannot access, reached only through a base class inherited with private:internal
        // by a base class (access Inaccessible in the merged member table), is not a candidate for a name in the
        // class (issue #6667)
        if (omi && access == Inaccessible) {
            omi = nullptr;
        }
        if (omi) {
            memberTypeInfo = omi->getTypeInfo();
        }

        return omi ? 0 : -1;
    }

    DLLLOCAL int parseCheckInternalMemberAccess(const char* mem, const QoreTypeInfo*& memberTypeInfo,
            const QoreProgramLocation* loc, int pflag = 0) const {
        const_cast<qore_class_private*>(this)->parseInitPartial();
        // the members of the base classes must be imported, so that a member that this class cannot access is found
        // with its access in this class (issue #6669): parseInit() can initialize the class partially without them
        const_cast<qore_class_private*>(this)->initializeMembers();

        // throws a parse exception if there are public members and the name is not valid
        const qore_class_private* qc = nullptr;
        ClassAccess access;
        const QoreMemberInfo* omi = parseFindMember(mem, qc, access);
        // a member that the class cannot access, reached only through a base class inherited with private:internal
        // by a base class (access Inaccessible in the merged member table), is refused as the name alone is (issue
        // #6669; see parseResolveInternalMemberAccess())
        if (omi && access == Inaccessible) {
            parse_error(*loc, "illegal access to member '%s' of class '%s', which class '%s' inherits through a "
                "class inherited with private:internal", mem, qc->memberDiagnosticName(), memberDiagnosticName());
            memberTypeInfo = nullptr;
            return -1;
        }
        // a class that sandboxed code declared cannot use the private members of a class that trusted code declared
        // (qore#6843)
        if (omi && access > Public && omi->declaredNonPublic()
                && parseCheckSandboxPrivateAccess(loc, omi->getClass(), parse_get_class_priv(), "member", mem)) {
            memberTypeInfo = nullptr;
            return -1;
        }
        int rc = 0;
        if (omi) {
            // issue #3355: to handle out of order initialization properly, we need to ensure that the member is
            // initialized before accessing its type.  We cannot rely on calling members.parseInit() here because
            // we may have already been called by this call
            rc = const_cast<QoreMemberInfo*>(omi)->parseInit(mem, selfid);
            memberTypeInfo = omi->parseGetTypeInfo();
        }

        if (!omi && (member_write_gate || (!(pflag & PF_FOR_ASSIGNMENT)
                && memberGate && memberGate->isBuiltin()))) {
            memberTypeInfo = autoTypeInfo;
            return rc;
        }
        if (!omi) {
            // one error for one access; see parseCheckMemberAccess(): an undeclared member with the name of a method
            // of the class is the method without its call (issue #2967), unless a gate handles the access
            qore_class_private* self = const_cast<qore_class_private*>(this);
            if (((pflag & PF_FOR_ASSIGNMENT) ? !member_write_gate : !memberGate)
                    && (self->parseFindNormalMethodIntern(mem, this) || self->parseFindStaticMethodIntern(mem, this))) {
                parse_error(*loc, "member '%s' of class '%s' is not declared, and '%s' is a method of the class: "
                    "a method is called with an argument list, as in %s()", mem, memberDiagnosticName(), mem, mem);
                if (!rc) {
                    rc = -1;
                }
            } else if (parseHasPublicMembersInHierarchy()) {
                parse_error(*loc, "illegal access to unknown member '%s' in class '%s' which has a public member " \
                    "list (or inherited public member list)", mem, memberDiagnosticName());
                if (!rc) {
                    rc = -1;
                }
            } else if (parse_check_parse_option(PO_REQUIRE_TYPES)) {
                parse_error(*loc, "member '%s' of class '%s' referenced has no type information because it was not " \
                    "declared in a public or private member list, but parse options require type information for " \
                    "all declarations", mem, memberDiagnosticName());
                if (!rc) {
                    rc = -1;
                }
            }
        }
        return rc;
    }

    DLLLOCAL bool parseHasPublicMembersInHierarchy() const {
        if (has_public_memdecl || pending_has_public_memdecl)
            return true;

        return scl ? scl->parseHasPublicMembersInHierarchy() : false;
    }

    /** this = the object's class

        @param mem the member name
        @param class_ctx the current class context

        @return the class context for the member or nullptr if it should be stored in the standard object data hash
    */
    DLLLOCAL const qore_class_private* runtimeGetMemberContext(const char* mem, const qore_class_private* class_ctx) const {
        // #6272: when neither this class nor the class context has a private:internal member (also not one of a
        // parent class), every member is held in the object's main data, whatever the class context: the result is
        // known without looking the member up
        if (members.isFrozen() && !members.hasInternalEntries()
                && (!class_ctx || class_ctx == this
                    || (class_ctx->members.isFrozen() && !class_ctx->members.hasInternalEntries()))) {
#ifdef DEBUG
            // debug builds check that the full resolution agrees
            const QoreMemberInfo* dbg_info = runtimeGetMemberInfo(mem, class_ctx);
            assert(!dbg_info || !dbg_info->getClassContext(class_ctx));
#endif
            return nullptr;
        }
        const QoreMemberInfo* info = runtimeGetMemberInfo(mem, class_ctx);
        //printd(5, "qore_class_private::runtimeGetMemberContext() this: %p '%s' mem: '%s' info: %p member class: %p '%s' ctx(%p): %p (size: %d)\n", this, name.c_str(), mem, info, info ? info->getClass() : nullptr, info ? info->getClass()->name.c_str() : "n/a", class_ctx, info ? info->getClassContext(class_ctx) : nullptr, info ? info->getContextSize() : 0);
        return info ? info->getClassContext(class_ctx) : nullptr;
    }

#ifdef DEBUG
    //! returns true if an access to the member in the class context would miss a system class's internal member
    /** this = the object's class; true if every declaration of the member is private:internal, the member is
        declared by a system class, and the class context cannot reach it: such an access goes to the object's main
        data, so C++ code that accesses a private:internal member of a system class by name must give the declaring
        class (QoreObject::getReferencedMemberNoMethod(const char*, const QoreClass*, ExceptionSink*),
        QoreObject::setInternalMemberValue()); used by the debug assertions of the accesses without a class, which
        also check that the main data does not hold the name, as a member written from outside the class can
        (qore#6839)
    */
    DLLLOCAL bool runtimeMissesInternalOnlyMember(const char* mem, const qore_class_private* class_ctx) const {
        const QoreMemberInfo* info = members.find(mem);
        return info && (info->access == Internal || info->access == Inaccessible) && info->getClass()
            && info->getClass()->sys && !info->getClassContext(class_ctx);
    }
#endif

    DLLLOCAL bool runtimeIsMemberInternal(const char* mem) const {
        QoreMemberInfo* info = members.find(mem);
        return info && info->isLocalInternal() ? true : false;
    }

    /**
        this = the object's class

        @param mem the member name
        @param access output variable for the access of the member
        @param class_ctx the current class context; class_ctx is only set if it is present and accessible, so we only need to check for internal access here

        @return the member found or nullptr if not found
    */
    //! inline in the paths of a member access whatever the size of their translation units (issue #6760)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const QoreMemberInfo* runtimeGetMemberInfo(const char* mem,
            const qore_class_private* class_ctx) const {
        return runtimeGetMemberInfo(mem, strlen(mem), class_ctx);
    }

    //! as runtimeGetMemberInfo() for the member name \a mem of \a len bytes
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const QoreMemberInfo* runtimeGetMemberInfo(const char* mem, size_t len,
            const qore_class_private* class_ctx) const {
        QoreMemberInfo* info;
        if (class_ctx) {
            info = class_ctx->members.find(mem, len);
            if (info && info->isLocalInternal()) {
                return info;
            }
        } else {
            info = nullptr;
        }

        if (class_ctx != this) {
            info = members.find(mem, len);
        }

        if (info && info->access == Inaccessible && !info->getClassContext(class_ctx)) {
            info = nullptr;
        }

        return info;
    }

    //! returns true if the member found with runtimeGetMemberInfo() can be used in the class context (issue #6640)
    /** this = the object's class; \a class_ctx as for runtimeGetMemberInfo(): set only if it has private access to
        this class.  A member that is not public needs a class context; a member that this class inherits through a
        class that it inherits with \c private:internal (access \c Internal, not declared here) needs the class
        context of this class, or of a class that this class inherits and that is or inherits the class that declares
        the member (whose own methods use it on the objects of this class): a subclass of this class, another base
        class of it or another class with private access to it cannot use it
    */
    // Always inline the tiny fast-path checks into callers (8 call sites, including checkMemberAccessGetTypeInfoT);
    // the hierarchy walk is already split out of line into QORE_INTERN_NOINLINE runtimeCheckMemberAccessContext(),
    // so SCU inline-unit-growth shifts cannot push this fast path out of line (qore#9629)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeCheckMemberAccess(const QoreMemberInfo* info,
            const qore_class_private* class_ctx) const {
        // the usual cases inline, so that the member access stays small enough to be inlined in its callers
        if (info->access <= Public) {
            return true;
        }
        if (!class_ctx) {
            return false;
        }
        // the class itself and the class that declares a private member, inline; the other contexts out of line, and
        // the class itself if sandboxed code declared it and it inherits private members of a class that trusted code
        // declared (qore#6843)
        if (class_ctx == this) {
            if (__builtin_expect(!sandbox_private_members, 1)) {
                return true;
            }
        } else if (info->access == Private && class_ctx == info->getClass()) {
            return true;
        }
        return runtimeCheckMemberAccessContext(info, class_ctx);
    }

    //! returns true if the member \a mem of an object of this class, which is in the object's member data, can be
    //! used in the class context \a class_ctx (issue #6760); not inline, for the loops over the members of an object
    DLLLOCAL QORE_INTERN_NOINLINE bool runtimeCanUseMember(const char* mem, const qore_class_private* class_ctx) const;

    //! the part of runtimeCheckMemberAccess() for a class context that is neither this class nor the class that
    //! declares a private member; not inline, as it walks the class hierarchy
    DLLLOCAL QORE_INTERN_NOINLINE bool runtimeCheckMemberAccessContext(const QoreMemberInfo* info,
            const qore_class_private* class_ctx) const;

    //! returns true if \a class_ctx is \a decl, the class that declares a private member, or inherits it (issue
    //! #6760); not inline, as it walks the class hierarchy
    DLLLOCAL QORE_INTERN_NOINLINE static bool checkPrivateMemberContext(const qore_class_private* class_ctx,
            const qore_class_private* decl);

    //! returns true if \a class_ctx can use a member declared in \a decl that this class inherits through a class
    //! inherited with \c private:internal: it is this class, or a class that this class inherits and that is or
    //! inherits \a decl (issue #6640); not inline, as it walks the class hierarchy
    DLLLOCAL bool checkInheritedInternalMemberContext(const qore_class_private* class_ctx,
            const qore_class_private* decl) const;

    //! returns true if a member found with parseFindMember() can be used in the parse class context (issue #6640)
    /** As runtimeCheckMemberAccess() for a member inherited through a class inherited with \c private:internal; the
        other access rules are checked by the caller

        @param info the member found
        @param qc the class that declares the member, as returned by parseFindMember()
        @param access the access of the member in this class, as returned by parseFindMember()
    */
    DLLLOCAL bool parseCheckInheritedInternalMemberAccess(const QoreMemberInfo* info, const qore_class_private* qc,
            ClassAccess access) const {
        // a private:internal member declared in this class is checked by the caller
        if (access < Internal || (info->local() && qc == this)) {
            return true;
        }
        const qore_class_private* class_ctx = parse_get_class_priv();
        return class_ctx && checkInheritedInternalMemberContext(class_ctx, qc);
    }

    //! returns true if a private member declared in \a qc can be used in the parse class context (issue #6760)
    /** A private member is reachable only from the class that declares it and its subclasses; the other access rules
        are checked by the caller

        @param qc the class that declares the member, as returned by parseFindMember()
        @param access the access of the member in this class, as returned by parseFindMember()
    */
    DLLLOCAL bool parseCheckPrivateMemberAccess(const qore_class_private* qc, ClassAccess access) const {
        if (access != Private) {
            return true;
        }
        const qore_class_private* class_ctx = parse_get_class_priv();
        return class_ctx && (class_ctx == this || class_ctx == qc || checkPrivateMemberContext(class_ctx, qc));
    }

    //! returns the member that a call of the name made through the code that a member holds may use (qore#6487)
    /** this = the object's class; a call through a member (`o.x(...)` where `x` is a member that holds a closure or a
        call reference) applies the access rules of a read of the member, exactly: the class context is used only if
        it is in the hierarchy of the object's class (as qore_object_private::checkMemberAccess() callers make it:
        runtimeCheckPrivateClassAccess()), and a private or internal member is not accessible without one

        @param mem the member name
        @param class_ctx the class context of the call; set to nullptr if it cannot access private members of this
        class, so that the caller continues with the context that the member read would use

        @return the member, or nullptr if there is none or the member is not accessible: the call then goes on as for
        a name that is no member (a pseudo-method, the methodGate or METHOD-DOES-NOT-EXIST)
    */
    DLLLOCAL const QoreMemberInfo* runtimeGetCallableMemberInfo(const char* mem,
            const qore_class_private*& class_ctx) const {
        if (class_ctx && !runtimeCheckPrivateClassAccess(class_ctx)) {
            class_ctx = nullptr;
        }
        const QoreMemberInfo* info = runtimeGetMemberInfo(mem, class_ctx);
        if (info && !runtimeCheckMemberAccess(info, class_ctx)) {
            return nullptr;
        }
        return info;
    }

    DLLLOCAL const QoreMemberInfo* parseFindMember(const char* mem, const qore_class_private*& qc, ClassAccess& access) const {
        access = Public;
        const_cast<qore_class_private*>(this)->initialize();
        return parseFindMemberNoInit(mem, qc, access, true);
    }

    // returns the member if it's defined and reachable from the class and cannot be declared again in the top-level class
    /** if the member is reachable through private inheritance and can be declared again, then nullptr is returned
    */
    DLLLOCAL const QoreMemberInfo* parseFindMemberNoInit(const char* mem, const qore_class_private*& qc, ClassAccess& access, bool toplevel) const {
        const QoreMemberInfo* mi = members.find(mem);
        if (mi) {
            ClassAccess ma = mi->getAccess();
            if (toplevel || ma < Internal) {
                if (access < ma) {
                    access = ma;
                }
                qc = mi->getClass();
                return mi;
            }
        }

        return scl ? scl->parseFindMember(mem, qc, access, true) : 0;
    }

    DLLLOCAL const QoreVarInfo* parseFindVar(const char* vname, const qore_class_private*& qc, ClassAccess& access, bool toplevel) const {
        //printd(5, "parseFindVar() this: %p cls: %p (%s) scl: %p\n", this, cls, cls->getName(), scl);

        QoreVarInfo* vi = vars.find(const_cast<char*>(vname));

        if (vi) {
            qc = this;
            access = vi->getAccess();
            return vi;
        }

        return scl ? scl->parseFindVar(vname, qc, access, toplevel) : nullptr;
    }

    //! Checks that the declarations \a b_mi and \a l_mi of a member of the hierarchy of the class \a cname can be
    //! combined; raises a parse exception if not, as for every two declarations but those of two system classes
    //! (qore#6772)
    DLLLOCAL int parseCheckClassHierarchyMembers(const char* mname, const QoreMemberInfo& b_mi,
            const QoreMemberInfo& l_mi, const char* cname) const;

    DLLLOCAL int checkExistingVarMember(const char* dname, const QoreMemberInfoBaseAccess* mi, const QoreMemberInfoBaseAccess* omi, const qore_class_private* qc, ClassAccess oaccess, bool var = false) const;

    DLLLOCAL int parseCheckVar(const char* dname, const QoreVarInfo* vi) const {
        const qore_class_private* qc = 0;
        ClassAccess access;
        const QoreVarInfo* ovi = parseFindVar(dname, qc, access, true);
        //printd(5, "parseCheckVar() %s cls: %p (%s)\n", dname, sclass, sclass ? sclass->getName() : "n/a");
        if (!ovi) {
            if (parseHasConstant(dname)) {
                parse_error(*vi->loc, "'%s' has already been declared as a constant in class '%s' and therefore cannot be also declared as a static class variable in the same class with the same name", dname, name.c_str());
                return -1;
            }
            return 0;
        }

        return checkExistingVarMember(dname, vi, ovi, qc, access, true);
    }

    DLLLOCAL int parseCheckMember(const char* mem, const QoreMemberInfo* mi) const {
        const qore_class_private* qc = nullptr;
        ClassAccess access = Public;
        const QoreMemberInfo* omi = parseFindMemberNoInit(mem, qc, access, true);
        if (!omi) {
            return 0;
        }

        return checkExistingVarMember(mem, mi, omi, qc, omi->access);
    }

    DLLLOCAL int parseCheckMemberInBaseClasses(const char* mem, const QoreMemberInfo* mi) const {
        const qore_class_private* qc = nullptr;
        ClassAccess access = Public;
        // issue #2970: do not check classes inherited by direct parents with private:internal inheritance
        // as these members cannot cause a conflict
        const QoreMemberInfo* omi = scl ? scl->parseFindMember(mem, qc, access, false) : nullptr;
        if (!omi || (omi->getClass() == mi->getClass())) {
            return 0;
        }

        return checkExistingVarMember(mem, mi, omi, qc, omi->access);
    }

    DLLLOCAL int parseCheckSystemCommitted(const QoreProgramLocation* loc) {
        if (sys) {
            parse_error(*loc, "cannot modify system class '%s'", name.c_str());
            return -1;
        }
        if (committed) {
            parse_error(*loc, "cannot modify user class '%s' once it's been committed", name.c_str());
            return -1;
        }
        return 0;
    }

    DLLLOCAL void parseAddMember(char* mem, ClassAccess access, QoreMemberInfo* memberInfo) {
        memberInfo->access = access;
        if (!parseCheckSystemCommitted(memberInfo->loc) && !parseCheckMember(mem, memberInfo)) {
            if (!has_new_user_changes) {
                has_new_user_changes = true;
            }
            if (!has_sig_changes) {
                has_sig_changes = true;
            }
            memberInfo->setDeclaringClass(this);
            if (!has_transient_member && memberInfo->getTransient()) {
                has_transient_member = true;
            }
            //printd(5, "qore_class_private::parseAddMember() this: %p %s adding %s %p %s\n", this, name.c_str(), privpub(access), mem, mem);
            members.addNoCheck(mem, memberInfo);
            return;
        }

        free(mem);
        delete memberInfo;
    }

    DLLLOCAL void parseAddStaticVar(char* dname, ClassAccess access, QoreVarInfo* VarInfo) {
        VarInfo->access = access;
        VarInfo->decl_cls = this;
        if (!parseCheckSystemCommitted(VarInfo->loc) && !parseCheckVar(dname, VarInfo)) {
            if (!has_new_user_changes) {
                has_new_user_changes = true;
            }
            if (!has_sig_changes) {
                has_sig_changes = true;
            }

            //printd(5, "qore_class_private::parseAddStaticVar() this: %p %s adding %p %s\n", this, name.c_str(), mem, mem);
            vars.addNoCheck(dname, VarInfo);
            return;
        }

        free(dname);
        delete VarInfo;
    }

    DLLLOCAL void addBuiltinConstant(const char* cname, QoreValue value, ClassAccess access = Public, const QoreTypeInfo* cTypeInfo = nullptr) {
        assert(!constlist.inList(cname));
        if (!sys) {
            sys = committed = true;
        }
        constlist.add(cname, value, cTypeInfo, access);
    }

    //! Add a constant to a user class during AOT deserialization (does NOT set sys flag)
    /** Constructs the `ConstantEntry` directly with `builtin=false` so it is
        correctly marked as user-originated — `ConstantList::add()` unconditionally
        sets `builtin=true`, which matches the system-constant add path used for
        builtin namespaces but not user classes.  Leaving `builtin=true` here
        makes `ConstantEntry::isUser()` return false, which causes the AOT
        fallback-source transplant in QoreAOTRuntime to skip the NOTHING-valued
        constant (the transplant guard explicitly filters on `isUser()` to avoid
        touching system constants).  Without this, class constants whose init
        function was flagged `has_unsupported_exprs` at AOT compile time never
        get populated by the fallback parse and raise `AOT-PENDING-CONSTANT` on
        first runtime access (e.g. `DbTableDataProvider::ProviderInfo`).
    */
    DLLLOCAL void addUserConstant(const char* cname, QoreValue value, ClassAccess access = Public,
            const QoreTypeInfo* cTypeInfo = nullptr) {
        assert(!constlist.inList(cname));
        const QoreTypeInfo* ti = (cTypeInfo
                || (value.hasNode() && value.getInternalNode()->needs_eval()))
            ? cTypeInfo
            : value.getTypeInfo();
        ConstantEntry* ce = new ConstantEntry(&loc_builtin, cname, value, ti,
            /*n_pub=*/true, /*n_init=*/true, /*n_builtin=*/false, access);
        constlist.addEntry(cname, ce);
    }

    DLLLOCAL void addBuiltinStaticVar(const char* vname, QoreValue value, ClassAccess access = Public, const QoreTypeInfo* vTypeInfo = nullptr);

    DLLLOCAL void addBuiltinStaticVarWithAccessors(const char* vname, ClassAccess access,
            const QoreTypeInfo* vTypeInfo, q_static_var_get_t get, q_static_var_set_t set, const void* ptr,
            q_static_var_del_t del);

    DLLLOCAL void parseAssimilateConstants(ConstantList &cmap, ClassAccess access) {
        assert(!sys && !committed);
        if (!has_new_user_changes)
            has_new_user_changes = true;
        if (!has_sig_changes)
            has_sig_changes = true;

        // set access if necessary
        cmap.setAccess(access);
        constlist.assimilate(cmap, "class", name.c_str());
    }

    DLLLOCAL void parseAddConstant(const QoreProgramLocation* loc, const std::string &cname, QoreValue val,
            ClassAccess access, const QoreTypeInfo* typeInfo = nullptr, QoreParseTypeInfo* parseTypeInfo = nullptr) {
        ValueHolder val_holder(val, nullptr);
        if (parseCheckSystemCommitted(loc)) {
            delete parseTypeInfo;
            return;
        }
        if (parseHasVar(cname.c_str())) {
            parse_error(*loc, "'%s' has already been declared as a static variable in class '%s' and therefore cannot be also declared as a constant in the same class with the same name", cname.c_str(), name.c_str());
            delete parseTypeInfo;
            return;
        }
        if (!has_new_user_changes)
            has_new_user_changes = true;
        if (!has_sig_changes)
            has_sig_changes = true;

        //printd(5, "parseAddConstant() this: %p cls: %p const: %s access: %d\n", this, cls, cname.c_str(), access);

        constlist.parseAdd(loc, cname, val_holder.release(), access, name.c_str(), typeInfo, parseTypeInfo);
    }

    DLLLOCAL bool parseHasVar(const char* vn) {
        return vars.inList(vn);
    }

    DLLLOCAL bool parseHasConstant(const std::string &cname) const {
        return constlist.inList(cname);
    }

    DLLLOCAL QoreValue parseFindLocalConstantValue(const char* cname, const QoreTypeInfo*& cTypeInfo, bool& found,
            const QoreProgramLocation* consumer_loc = nullptr) {
        parseInitConstants();

        // first check committed constants
        ClassAccess access = Public;
        QoreValue rv = constlist.find(cname, cTypeInfo, access, found, consumer_loc);

        // check for accessibility to private constants
        if (found && (access > Public)) {
            qore_class_private* class_ctx = parse_get_class_priv();
            // a class that sandboxed code declared cannot use the private constants of a class that trusted code
            // declared (qore#6843)
            if ((access >= Internal && class_ctx != this) || !parseCheckPrivateClassAccess(class_ctx)
                    || sandboxDeniesPrivateAccess(this, class_ctx)) {
                rv.clear();
                cTypeInfo = nullptr;
                found = false;
            }
        }

        //printd(5, "qore_class_private::parseFindLocalConstantValue(%s) this: %p (cls: %p %s) rv: %p\n", cname, this,
        //  cls, name.c_str(), rv);
        return rv;
    }

    DLLLOCAL QoreValue parseFindConstantValue(const char* cname, const QoreTypeInfo*& cTypeInfo, bool& found,
            const qore_class_private* class_ctx, const QoreProgramLocation* consumer_loc = nullptr) {
        found = false;
        return parseFindConstantValueIntern(cname, cTypeInfo, found, class_ctx, consumer_loc);
    }

    DLLLOCAL QoreValue parseFindConstantValueIntern(const char* cname, const QoreTypeInfo*& cTypeInfo, bool& found,
            const qore_class_private* class_ctx, const QoreProgramLocation* consumer_loc = nullptr);

    //! the search of parseFindConstantValueIntern() in the class itself: \a found is set only for an accessible
    //! constant
    DLLLOCAL QoreValue parseFindLocalAccessibleConstantValue(const char* cname, const QoreTypeInfo*& cTypeInfo,
            bool& found, const qore_class_private* class_ctx, const QoreProgramLocation* consumer_loc);

    DLLLOCAL QoreVarInfo* parseFindLocalStaticVar(const char* vname) const {
        QoreVarInfo* vi = vars.find(vname);

        // a class that sandboxed code declared cannot use the private static variables of a class that trusted code
        // declared (qore#6843)
        if (vi && (vi->access > Public) && (!parseCheckPrivateClassAccess()
                || sandboxDeniesPrivateAccess(this, parse_get_class_priv())))
            vi = nullptr;

        return vi;
    }

    DLLLOCAL QoreVarInfo* parseFindStaticVar(const char* vname, const QoreClass*& qc, ClassAccess& access, bool check = false) const {
        access = Public;
        return parseFindStaticVarIntern(vname, qc, access, check, true);
    }

    DLLLOCAL QoreVarInfo* parseFindStaticVarIntern(const char* vname, const QoreClass*& qc, ClassAccess& access, bool check, bool toplevel) const {
        bool stop = false;
        QoreVarInfo* vi = parseFindLocalStaticVarIntern(vname, qc, access, check, toplevel, stop);
        if (vi || stop) {
            return vi;
        }

        return scl ? scl->parseFindStaticVar(vname, qc, access, check, toplevel) : nullptr;
    }

    //! the search of parseFindStaticVarIntern() in the class itself
    /** @param stop set to true if the class has the variable but it is not accessible: the search stops in this class
        and its base classes are not searched
    */
    DLLLOCAL QoreVarInfo* parseFindLocalStaticVarIntern(const char* vname, const QoreClass*& qc, ClassAccess& access,
            bool check, bool toplevel, bool& stop) const {
        QoreVarInfo* vi = vars.find(vname);

        if (vi) {
            ClassAccess va = vi->getAccess();
            if (toplevel || va != Internal) {
                if (access < va) {
                    access = va;
                }

                // return null and stop searching in this class if we should verify access, and the var is not accessible:
                // an internal member is accessible only in its own class, not in subclasses
                // a class that sandboxed code declared cannot use the private static variables of a class that
                // trusted code declared (qore#6843)
                if (check && (access > Public)
                    && ((access >= Internal && parse_get_class_priv() != this) || !parseCheckPrivateClassAccess()
                        || (va > Public && sandboxDeniesPrivateAccess(this, parse_get_class_priv())))) {
                    stop = true;
                    return nullptr;
                }

                qc = cls;
                return vi;
            }
        }

        return nullptr;
    }

    //! adds a member
    /** @param loc the location of its declaration, if known (code read from an AOT image)
    */
    DLLLOCAL void addMember(const char* mem, ClassAccess access, const QoreTypeInfo* n_typeinfo, QoreValue initial_value,
            const QoreProgramLocation* loc = nullptr);

    //! adds a member, which the map owns from here on, with a copy of its name; the name and \a info are freed if
    //! the map does not keep them (qore#7701)
    /** The flag of a public member declaration is set before the member is added, as the map of a class that is not
        finalized keeps the member also if its index cannot be updated; it is cleared again if the map does not keep
        the member, as it makes the objects of the class reject the members that it does not declare
    */
    DLLLOCAL void addOwnedMember(const char* mem, ClassAccess access, QoreMemberInfo* info);

    DLLLOCAL void insertBuiltinStaticMethod(QoreMethod* m) {
        assert(m->isStatic());
        //printd(5, "QoreClass::insertBuiltinStaticMethod() %s::%s() size: %d\n", name.c_str(), m->getName(), numMethods());
        shm[m->getName()] = m;
        // maintain method counts (safely inside parse lock)
        ++num_static_methods;
        if (!sys) {
            sys = committed = true;
        }
        // check for special methods (except constructor and destructor) and abort if found
        assert(!checkSpecialStaticIntern(m->getName()));
        // add ancestors
        addStaticAncestors(m);
    }

    DLLLOCAL void insertBuiltinMethod(QoreMethod* m, bool special_method = false) {
        assert(!m->isStatic());
        //printd(5, "QoreClass::insertBuiltinMethod() %s::%s() size: %d\n", name.c_str(), m->getName(), numMethods());
        hm[m->getName()] = m;
        // maintain method counts (safely inside parse lock)
        ++num_methods;
        if (!sys) {
            sys = committed = true;
        }
        // check for special methods (except constructor and destructor)
        if (!special_method && !checkAssignSpecialIntern(m))
            // add ancestors
            addAncestors(m);
    }

    DLLLOCAL void recheckBuiltinMethodHierarchy();

    DLLLOCAL void addNewAncestors(QoreMethod* m) {
        if (!scl) {
            return;
        }

        scl->addNewAncestors(m);
    }

    DLLLOCAL void addNewStaticAncestors(QoreMethod* m) {
        if (!scl) {
            return;
        }

        scl->addNewStaticAncestors(m);
    }

    DLLLOCAL void addStaticAncestors(QoreMethod* m) {
        if (!scl) {
            return;
        }

        scl->addStaticAncestors(m);
    }

    DLLLOCAL void addAncestors(QoreMethod* m) {
        assert(strcmp(m->getName(), "constructor"));

        if (!scl) {
            return;
        }

        scl->addAncestors(m);
    }

    //! adds the static methods of the base classes that the method overrides, to the most distant base class
    /** @param cache the access of the ancestors, computed once for the methods of the class (qore#7410)
    */
    DLLLOCAL void parseAddStaticAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr) {
        if (!scl) {
            return;
        }

        scl->parseAddStaticAncestors(m, cache);
    }

    //! adds the methods of the base classes that the method overrides, to the most distant base class
    /** @param cache the access of the ancestors, computed once for the methods of the class (qore#7410)
    */
    DLLLOCAL void parseAddAncestors(QoreMethod* m, AncestorAccessCache* cache = nullptr) {
        //printd(5, "qore_class_private::parseAddAncestors(%p %s) this: %p cls: %p %s scl: %p\n", m, m->getName(), this, cls, name.c_str(), scl);
        assert(strcmp(m->getName(), "constructor"));

        if (!scl) {
            return;
        }

        scl->parseAddAncestors(m, cache);
    }

    DLLLOCAL int initMembers(QoreObject& o, bool& need_scan, ExceptionSink* xsink) const;
    //! initializes local transient members of \a o during deserialization in object and declaring-class context
    DLLLOCAL int initTransientMembers(QoreObject& o, ExceptionSink* xsink) const;
    //! initializes the members of the member initialization list \a mig; called by initMembers() with the object
    //! context set
    DLLLOCAL int initMemberList(const MemberInitGen& mig, QoreObject& o, bool& need_scan, ExceptionSink* xsink) const;

    //! returns the member initialization list that objects of the class use (see member_init_cur)
    DLLLOCAL const MemberInitGen& memberInit() const {
        return *member_init_cur.load(std::memory_order_acquire);
    }

    DLLLOCAL int initMember(QoreObject& o, bool& need_scan, const char* member_name, const QoreMemberInfo& info, const qore_class_private* member_class_ctx, ExceptionSink* xsink) const;

    DLLLOCAL void clearConstants(ConstantReleaseList& l) {
        if (const_refs.ROdereference()) {
            releaseConstantCascade([&l](qore_class_private& qc) {
                qc.constlist.clear(l);
            });
        }
    }

    //! Appends the values of the class's constants to \a l, leaving them as they are, if a Program holds all references
    //! to them, so that clearConstants() will clear them (qore#8590)
    /** The constants of a class that another Program shares are not cleared by the teardown of this one, so their
        objects are not its to delete.

        @param l the values
        @param holds the references that all class lists of the Program hold: one Program can hold several references to
        the constants of a class, as each subclass of it can hold one for the Program (see holdParentData() and
        QoreClassParentRefs).  A class whose number is not needed is not there.  The number for this class is set to
        zero, so that its values are appended only once: each value in the list stands for one reference that a constant
        holds (see QoreConstantOnlyObjectFinder)
    */
    DLLLOCAL void collectConstantValues(std::vector<QoreValue>& l, class_const_holds_t& holds) const {
        if (constlist.empty()) {
            return;
        }
        int count = const_refs.reference_count();
        auto i = holds.counts.find(this);
        if (i == holds.counts.end()) {
            if (count == 1) {
                // the caller holds it, so this is not called for the class again
                constlist.collectValues(l);
            }
            return;
        }
        if (!i->second) {
            return;
        }
        if (count == i->second) {
            constlist.collectValues(l);
        }
        i->second = 0;
    }

    DLLLOCAL void clearConstants(ExceptionSink* xsink) {
        if (const_refs.ROdereference()) {
            releaseConstantCascade([xsink](qore_class_private& qc) {
                qc.constlist.deleteAll(xsink);
            });
        }
    }

    //! Releases a Program's reference to the values of the static variables when the Program's data is cleared
    /** @param xsink for exceptions raised by destructors
        @param defines true if the Program defines the class (its class list holds the wrapper that created it): it
        then releases the values even if other Programs still share them; see var_refs
        @param owner_id the ID of the Program that defines the class, if \a defines is true and the class list
        belongs to a Program (not for a namespace without one): the other Programs cannot access the variables
        afterwards; see releaseVarValues()
    */
    DLLLOCAL void clear(ExceptionSink* xsink, bool defines = false, qore_program_id_t owner_id = 0) {
        //printd(5, "qore_class_private::clear() this: %p '%s' %d -> %d\n", this, name.c_str(), var_refs.reference_count(), var_refs.reference_count() - 1);
        assert(defines || !owner_id);
        if (var_refs.ROdereference() || defines) {
            // issue #3521: only clear vars here; do not delete
            releaseVarValues(xsink, owner_id);
        }
    }

    //! Releases the values of the static variables and the key-value data
    /** Called by the Program that defines the class when its data is cleared or it is deleted, and by the Program
        that releases the last reference in var_refs, which no Program can take again (see varRef()); the values are
        released only once (values_released).  The destructors of the values run here; a Program that they create
        shares the class without sharing the values (see var_refs), so it never keeps them.

        The variables themselves are not deleted here; see data_refs.

        @param xsink for exceptions raised by destructors
        @param owner_id the ID of the Program that defines the class, if it releases the values, or 0
    */
    DLLLOCAL void releaseVarValues(ExceptionSink* xsink, qore_program_id_t owner_id = 0) {
        if (values_released.exchange(true)) {
            return;
        }
        // once the Program that defines the class has released the values, the other Programs cannot access the
        // variables any more, as they cannot run the class's code either (see QoreVarInfo::checkOwnerReleased());
        // each variable is marked before its value is released under its lock
        if (owner_id) {
            for (auto& i : vars.member_list) {
                i.second->setOwnerReleased(owner_id, name.c_str());
            }
        }
        vars.clear(xsink);
        // delete key-value data when the last program sharing this class is cleaned up; the data is taken under
        // the lock, as the destructors run by discarding it can set key values, which are released with the class
        // (see ~qore_class_private())
        kvmap_t kv;
        {
            std::lock_guard<std::mutex> al(dataLock());
            kv.swap(kvmap);
        }
        for (auto& i : kv) {
            i.second.discard(xsink);
        }
    }

    //! Releases the values of the static variables and the key-value data of a class whose parse is rolled back
    /** The variables stay until parseRollback() and derefClass() are called.

        @param ns_vars true if the entry of the class that the rollback took out of its list holds a reference to the
        values
        @param xsink for the exceptions that the release of the values raises
    */
    DLLLOCAL void parseRollbackValues(bool ns_vars, ExceptionSink* xsink) {
        if (has_new_user_changes || (ns_vars && var_refs.reference_count() == 1)) {
            releaseVarValues(xsink);
        }
    }

    //! Records whether the source Program that releases the class is that of a user module (qore#9252)
    /** @param pgm the Program; the caller holds dataLock()
    */
    DLLLOCAL void setReleasedInModuleLocked(const QoreProgram* pgm) {
        const bool in_module = qore_program_is_module(pgm);
        released_in_module.store(in_module);
        if (in_module) {
            qore_program_get_creators(pgm, released_creators);
        }
    }

    //! Releases the class data that a Program sharing the class holds, when the Program is deleted
    /** @param deref_vars whether the Program releases its reference to the values of the static variables
        (var_refs), i.e. its data has not been cleared with clear()
        @param deref_data whether the Program releases its reference to the static variables (data_refs), i.e. this
        is the first call for the Program
        @param pgm the Program whose namespace is deleted, if any
        @param xsink for exceptions raised by destructors

        The static variables are deleted by the Program that releases the last reference in data_refs, after the
        values have been released.  The source Program is released by the Program itself, or by the last Program
        sharing the class; another Program that shares the class is deleted while the class runs in the others, which
        still use it.
    */
    DLLLOCAL void deleteClassData(bool deref_vars, bool deref_data, const QoreProgram* pgm, ExceptionSink* xsink,
            bool defines = false) {
        // the Program that defines the class releases the values in any case; see clear()
        if (deref_vars && (var_refs.ROdereference() || defines)) {
            releaseVarValues(xsink, defines && pgm ? pgm->getProgramId() : 0);
        }
        // note: kvmap is cleared in clear() for the normal shutdown path (deref_vars=false)

        /*
        if (!const_refs.reference_count()) {
            constlist.deleteAll(xsink);
        }
        */
        // the source Program releases itself before its reference in data_refs, so that the Program that releases the
        // last one, possibly in another thread, does not release it again
#ifdef DEBUG
        if (pgm && spgm.load() == pgm) {
            if (dbg_class_release_t hook = dbg_class_release.load()) {
                hook(this, pgm);
            }
        }
#endif
        if (pgm && spgm.load() == pgm) {
            QoreProgram* expected = const_cast<QoreProgram*>(pgm);
            bool taken;
            {
                // a class whose sandboxed source Program is released is restricted from now on (qore#7303): the state
                // is decided once, and the restriction epoch changes only when it can make the class restricted
                const bool sandboxed = qore_program_is_sandboxed(pgm);
                std::unique_ptr<QoreRestrictionChangeHelper> rch(sandboxed ? new QoreRestrictionChangeHelper : nullptr);
                // see getReferencedSourceProgram()
                std::lock_guard<std::mutex> al(dataLock());
                released_spgm_id.store(pgm->getProgramId());
                released_sandboxed.store(sandboxed);
                // the options that the Program has when it releases the class, under the same lock (qore#8007)
                released_lent_restricted.store(qore_program_restricts_lent_domain(pgm));
                setReleasedInModuleLocked(pgm);
                taken = spgm.compare_exchange_strong(expected, nullptr);
            }
            if (taken) {
                // the method lookups cached for the class are no longer known to be stable (QoreCallTargetCheckCache,
                // issue #5824)
                qore_bump_method_dispatch_epoch();
                releaseSourceProgram(expected, xsink);
            }
        }
        if (deref_data) {
            releaseClassData(xsink);
        }
    }

    //! Releases a reference to the static variables; the last one deletes them and releases the source Program
    /** For the references of deleteClassData() and those to a parent class (see QoreClassParentRefs)

        @param xsink for exceptions raised by destructors
    */
    DLLLOCAL void releaseClassData(ExceptionSink* xsink) {
        if (data_refs.ROdereference()) {
            releaseVariableCascade([xsink](qore_class_private& qc) {
                qc.deleteVarsAndReleaseProgram(xsink);
            });
        }
    }

    //! Deletes the static variables, whose last reference was released, and releases the source Program
    /** See releaseClassData()
    */
    DLLLOCAL void deleteVarsAndReleaseProgram(ExceptionSink* xsink) {
        vars.del(xsink);
        QoreProgram* p = nullptr;
        // a class whose sandboxed source Program is released is restricted from now on (qore#7303); the state is
        // decided once, and the restriction epoch changes only when it can make the class restricted, before the
        // state is stored and outside dataLock() (a change of state can be paused between its changes of the
        // epoch in a debug build, and the lock must not be held then): if the release can restrict the class, the
        // epoch changes and the release is decided again under the lock
        std::unique_ptr<QoreRestrictionChangeHelper> rch;
        while (true) {
            {
                // see getReferencedSourceProgram()
                std::lock_guard<std::mutex> al(dataLock());
                QoreProgram* cur = spgm.load();
                if (!cur) {
                    break;
                }
                const bool sandboxed = qore_program_is_sandboxed(cur);
                if (!sandboxed || rch) {
                    released_spgm_id.store(cur->getProgramId());
                    released_sandboxed.store(sandboxed);
                    // the options of the Program that releases the class, decided with the sandboxed state
                    // under the same lock (qore#8007)
                    released_lent_restricted.store(qore_program_restricts_lent_domain(cur));
                    setReleasedInModuleLocked(cur);
                    p = spgm.exchange(nullptr);
                    break;
                }
            }
            rch.reset(new QoreRestrictionChangeHelper);
        }
        // the epoch changes again once the state is stored, before the Program is released (as above)
        rch.reset();
        if (p) {
            // see above
            qore_bump_method_dispatch_epoch();
            releaseSourceProgram(p, xsink);
        }
    }

    //! Returns true if the code of the class is sandboxed: it was defined by a Program with a sandbox manager
    /** A builtin class, and a class of a Program without a sandbox manager (system and module code), is trusted.  The
        sandbox manager of the source Program is read when called, so a manager set after the class was parsed counts;
        once the source Program has released the class, the state it had then is used.  Out of line, so that its lock
        (dataLock()) is not inlined in the callers, such as execDestructor() (qore#6732).
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isSandboxedCode() const;

    //! Returns true if the class was declared by code that a sandbox that does not trust its code governs (qore#7635)
    /** As isSandboxedCode(), with the trust rule of SandboxManager::isRestricted(): a sandbox that allows uncontrolled
        APIs trusts its code; fails closed.  Once the source Program has released the class, its state is not known
        and isSandboxedCode()'s is used, which is true whenever this is.  It decides whether the class is declared by
        sandboxed code for the private access to the declarations of trusted classes (isSandboxDeclared()), which
        trusts builtin classes itself.  Unlike isSandboxedCode(), a builtin class is judged by its source Program too
        (qore#7677): one without a source Program, as most are, is not restricted
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isRestrictedCode() const;

    //! Returns true if the destructor of the class runs as restricted code: never with cancellation deferred (see
    //! QoreDestructorCancelHelper) (qore#7737)
    /** A builtin class is trusted (as for isSandboxedCode()); any other class is judged by isRestrictedCode(): the
        destructor of a class of a trusted (governed) sandbox runs with the deferral of trusted code
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isRestrictedDestructorCode() const;

    //! Returns true if a sandbox governs the Program of the class and the deletion of a Program of that sandbox that
    //! the thread runs has used up its budget (qore#9751)
    /** The destructor of such a class is skipped then, without an exception, so that the deletion reports the end of
        its time once; the destructors of classes of other Programs (host classes, also as base classes of a class of
        the sandbox) are not, and the native part of a builtin class and the release of the members always run
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool deletionTimeOver(ExceptionSink* xsink = nullptr) const;

    //! Returns true if a sandbox governs the Program of the class (qore#9751)
    /** A class whose Program cannot be referenced (it is being deleted, or released by its last reference) counts as
        governed; this fails safe either way: a class of a sandbox does not get the budget of an object's host part,
        and a host class shares the budget of the object's sandbox part (see QoreObjectDestructorBudgets)
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isGovernedCode() const;

    //! Returns true if the class has a destructor or its default destructor releases its private data: the class has
    //! a part in the destruction of an object (see execBaseClassDestructor())
    DLLLOCAL bool hasDestructorPart() const {
        return destructor || (sys && defaultDestructorReleasesPrivateData());
    }

    //! Returns true if the destructor of the class is Qore code: the class has a user (Qore) destructor
    /** Used at the hard cap of a runaway exception release (QoreDestructorCancelHelper): a Qore destructor could
        raise again and keep the release from ending, so it is left out there.  A builtin destructor is run at the
        hard cap, so that it cannot keep a lock or a resource for good; the few builtin destructors that call a Qore
        method (AbstractThreadResource's cleanup(), AbstractConnectionPool's destroyResource(),
        SqlMutationDeclaration's popMutationDeclaration()) skip only that call at the hard cap
        (qore_exception_release_at_hard_cap()), doing their C++ work either way, so they need not be named here.
    */
    DLLLOCAL bool destructorIsQoreCode() const {
        return destructor && destructor->isUser();
    }

    //! Returns true if any class in this class's hierarchy has a destructor part and at least one class in the
    //! hierarchy is governed by a sandbox (qore#9788)
    DLLLOCAL QORE_INTERN_NOINLINE bool hasGovernedHierarchyDestructor() const;

    //! Checks whether constructing/copying/deserializing an instance of this class is refused after a sandbox's
    //! cleanup budget expired; raises SANDBOX-TIMEOUT and returns true if refused (qore#9788)
    DLLLOCAL QORE_INTERN_NOINLINE bool checkPostExpiryConstruction(ExceptionSink* xsink,
            const char* operation) const;

    //! Returns true if sandboxed code declared the class (qore#6843)
    /** For a committed class, the state of its Program when it was committed (sandbox_ctx); for a class being parsed,
        the state of its Program now (isRestrictedCode()) and the sandbox of the code that parses it, which is attached
        to the Program only when the code is committed (qore_program_private::pendingCreatorSandboxIsRestricted()): a
        class of a Program whose sandbox trusts its code (allows uncontrolled APIs) and that code that its sandbox
        trusts parses is not declared by sandboxed code (qore#7635); a builtin class is trusted
    */
    /** @param unknown the result when the state of a class being parsed cannot be told (another thread parses it,
        or it is not of the current Program): true for the class whose code would use a declaration, false for the
        class that declares it, so that the access is refused either way
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isSandboxDeclared(bool unknown) const;

    //! Returns true if the class lists Qore::SandboxSerializable among its direct parent classes (qore#7146)
    DLLLOCAL bool isSandboxSerializable() const;

    //! Returns true if sandboxed code may not serialize or set by deserialization the non-public members and static
    //! variables that the class declares (qore#7146)
    /** True for a class that trusted code declared (see isSandboxDeclared()) and that does not opt in with
        Qore::SandboxSerializable (see isSandboxSerializable()); a builtin class is protected
    */
    DLLLOCAL bool sandboxSerializationProtected() const {
        // a class whose declaring code cannot be told is protected (fails closed)
        return !isSandboxDeclared(false) && !isSandboxSerializable();
    }

    //! Returns true if the class or a base class has a non-public member that sandboxed code may not serialize
    //! (qore#7146)
    DLLLOCAL bool hasSandboxSerialState() const {
        return sandbox_serial_state;
    }

    //! Returns true if sandboxed code may not deserialize an object of the class (qore#7146)
    DLLLOCAL bool sandboxDeserializationRefused() const {
        return sandbox_deserial_refused;
    }

    //! Returns the class that declares the member \a mname non-public, as the class or a base class sees it, if that
    //! class is protected from sandboxed serialization (see sandboxSerializationProtected(), qore#7146), else nullptr
    /** @param internal set to true if the member is a \c private:internal member of this class
    */
    DLLLOCAL const qore_class_private* sandboxSerialProtectedDecl(const char* mname, bool& internal) const;

    //! Returns true if the class or a base class has a non-public static variable or a non-public member that the
    //! class declares (qore#7146)
    DLLLOCAL bool hasNonPublicState() const;

    //! Returns true if the code of \a class_ctx cannot use the private declarations of \a decl (qore#6843)
    /** A class that sandboxed code declared has no private access to the members, methods and static variables that
        a class that trusted code declared declares, on any object: for it they are as if they were
        \c private:internal.  The code of the class's own declarations, and the code of another class that sandboxed
        code declared, is not affected.

        @param decl the class that declares the member, method or static variable
        @param class_ctx the class context of the access
    */
    DLLLOCAL QORE_INTERN_NOINLINE static bool sandboxDeniesPrivateAccess(const qore_class_private* decl,
            const qore_class_private* class_ctx);

    //! Raises a parse error if the parse class context cannot use the private member, method or static variable
    //! \a what of class \a decl (qore#6843); returns -1 if an error was raised, 0 if not
    DLLLOCAL static int parseCheckSandboxPrivateAccess(const QoreProgramLocation* loc, const qore_class_private* decl,
            const qore_class_private* class_ctx, const char* kind, const char* what);

    //! Returns the variant of \a m that the method variant parsed now overrides, if the call of \a m being parsed is
    //! the call of the base class's version of the method by its override in the class context (qore#6843)
    /** The variant is the one of \a m with the parameter types of the variant whose code is parsed, which must be a
        variant of the method of the class context of the same name; it is the only variant of \a m that the call
        can select if it is private for a class context that sandboxed code declared.  Returns nullptr if the call is
        not such a call.
    */
    DLLLOCAL static const AbstractQoreFunctionVariant* parseGetSandboxSuperVariant(const QoreMethod* m,
            const qore_class_private* class_ctx);

    //! Returns how this class reaches \a target: 0 not at all, 1 only through the private inheritance of a class that
    //! trusted code declared, 2 otherwise (qore#6843)
    /** A method of \a target that this class reaches only through the private inheritance of a class that trusted
        code declared is private for the code of a class that sandboxed code declared

        @param target the class to reach
        @param restricted true if the path to this class already went through such an inheritance
    */
    DLLLOCAL QORE_INTERN_NOINLINE int sandboxPathAccess(const qore_class_private& target, bool restricted) const;

    //! Returns true if the variant search made now in this thread may select the private variant \a v in a class
    //! context that sandboxed code declared (see QoreSandboxSuperCall)
    DLLLOCAL static bool isSandboxSuperCallVariant(const AbstractQoreFunctionVariant* v);

    //! Returns true if the call made now in this thread on \a self may call the private variant \a v that its run
    //! time variant search selected in a class context that sandboxed code declared; the permission is then used up
    //! (see QoreSandboxSuperCall)
    DLLLOCAL static bool runtimeTakeSandboxSuperCall(const AbstractQoreFunctionVariant* v, const QoreObject* self);

    //! Sets the private variants that the variant search made now in this thread may select; returns the previous
    //! setting
    DLLLOCAL static QoreSandboxSuperCall setSandboxSuperCall(const QoreSandboxSuperCall& sc);

    //! Sets the private variants that the variant search of the call \a node, parsed now, may select; returns the
    //! previous setting (see QoreSandboxSuperCallParseHelper)
    DLLLOCAL static QoreSandboxSuperCallPending setSandboxSuperCallPending(const QoreSandboxSuperCallPending& p);

    //! Returns the private variants that the variant search of the call \a node may select (see
    //! QoreSandboxSuperCallParseHelper), or no variant if \a node is not the call that set them
    DLLLOCAL static QoreSandboxSuperCall getSandboxSuperCallPending(const void* node);

    //! Raises a parse error if \a v, the constructor variant that the base class constructor call of the class
    //! context selected, is a private constructor of a class that trusted code declared and the class context was
    //! declared by sandboxed code (qore#6843); returns -1 if an error was raised, 0 if not
    /** The error tells the host to give the base class a constructor that is not private; see
        QoreSandboxBaseInitializerPrivateCtor
    */
    DLLLOCAL static int parseCheckSandboxBaseConstructor(const QoreProgramLocation* loc,
            const AbstractQoreFunctionVariant* v, const qore_class_private* class_ctx);

    //! Raises a parse error if the parse class context cannot call the private method \a m that a parse-time lookup
    //! found (qore#6843); returns -1 if an error was raised, 0 if not
    /** An abstract method is looked up at run time, which checks the implementation called.

        @param loc the location of the call
        @param m the method found
        @param class_ctx the class context of the call
        @param base_call true if \a m is called on the object of the code (a call of a method of the class or of a
        base class); then the override of \a m can call it (see parseGetSandboxSuperVariant())
        @param objclass the class of the object of the call, if not the class context: a public method that it reaches
        only through the private inheritance of a class that trusted code declared cannot be called either
    */
    DLLLOCAL static int parseCheckSandboxMethodAccess(const QoreProgramLocation* loc, const QoreMethod* m,
            const qore_class_private* class_ctx, bool base_call, const qore_class_private* objclass = nullptr);

    //! Sets sandbox_serial_state and sandbox_deserial_refused when the class is committed (qore#7146)
    DLLLOCAL void initSandboxSerialization();

    //! Sets sandbox_ctx and sandbox_private_members when the class is committed (qore#6843)
    DLLLOCAL void initSandboxAccess();

    //! Returns a reference to the source Program of the class, or nullptr if it has released the class or is deleted
    /** spgm is cleared under dataLock() in deleteClassData() before the Program can be freed, so the Program read
        here under the lock is still allocated; a reference is taken only if it still has one (a Program whose last
        reference has been released is being deleted).  The caller must release the reference with deref().
    */
    DLLLOCAL QoreProgram* getReferencedSourceProgram() const {
        std::lock_guard<std::mutex> al(dataLock());
        QoreProgram* p = spgm.load();
        return p && p->optRef() ? p : nullptr;
    }

    //! Returns the source Program of the class to run its code in the calling thread, or nullptr if it has none
    /** If the thread already runs in the source Program (the usual case, a call made in the Program), the Program
        cannot be deleted while the thread is in it, and no reference is taken (\a referenced is false); otherwise a
        reference is taken as with getReferencedSourceProgram(), which the caller must release with deref()
    */
    /** @param referenced set to true if a reference was taken
        @param deleted if not null, set to true if the class has a source Program, but it is being deleted (its last
        reference has been released): the code of the class cannot run then
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreProgram* getSourceProgramForCall(bool& referenced,
            bool* deleted = nullptr) const {
        referenced = false;
        QoreProgram* p = spgm.load();
        if (!p) {
            return nullptr;
        }
        // the current Program is read only for a class that has a source Program
        return getSourceProgramForCallImpl(p, ::getProgram(), referenced, deleted);
    }

    //! The same, for a caller that has the Program that the thread runs in (\a current), as read from its thread data
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreProgram* getSourceProgramForCall(const QoreProgram* current,
            bool& referenced, bool* deleted = nullptr) const {
        referenced = false;
        QoreProgram* p = spgm.load();
        if (!p) {
            return nullptr;
        }
        return getSourceProgramForCallImpl(p, current, referenced, deleted);
    }

    //! Returns true if \a current, the Program that the thread runs in, is the source Program of the class
    /** Then getSourceProgramForCall() returns it without a reference: the fast call paths of methods test this inline
        before they call anything else (qore#7079)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool isSourceProgram(const QoreProgram* current) const {
        return current && spgm.load() == current;
    }

    //! the part of getSourceProgramForCall() for a class with the source Program \a p
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreProgram* getSourceProgramForCallImpl(QoreProgram* p,
            const QoreProgram* current, bool& referenced, bool* deleted) const {
        if (p == current) {
            return p;
        }
        // a module's Program stays allocated while any code can run (module lifetime): entering it fails once its
        // teardown has started, so no reference is needed
        if (spgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active()) {
            return p;
        }
        return getSourceProgramForCallSlow(referenced, deleted);
    }

    //! the part of getSourceProgramForCall() for a source Program that is neither current nor has module lifetime
    DLLLOCAL QORE_INTERN_NOINLINE QoreProgram* getSourceProgramForCallSlow(bool& referenced, bool* deleted) const {
        // If dynamic method lookup already holds a source-Program reference and entered it for this call (qore#8207),
        // reuse that holder (which lives on the caller's stack above CodeEvaluationHelper) instead of re-locking.
        if (QoreProgram* pending = qore_get_pending_source_program(spgm.load())) {
            return pending;
        }
        QoreProgram* p;
        {
            // see getReferencedSourceProgram()
            std::lock_guard<std::mutex> al(dataLock());
            p = spgm.load();
            if (p && p->optRef()) {
                referenced = true;
                if (qore_program_has_module_lifetime(p)) {
                    spgm_module_lifetime.store(true, std::memory_order_release);
                }
            } else if (p && !qore_program_torn_down_by_current_thread(p)) {
                // the Program's last reference has been released, and another thread deletes it
                p = nullptr;
                if (deleted) {
                    *deleted = true;
                }
            }
            // otherwise the Program is deleted by this thread, which runs the code of its classes while it deletes
            // their data (destructors, for example): the Program stays allocated until the deletion has returned
        }
#ifdef DEBUG
        if (p) {
            if (dbg_source_program_taken_t hook = dbg_source_program_taken.load()) {
                hook(this, p, referenced);
            }
        }
#endif
        return p;
    }

#ifdef DEBUG
    //! debug-only hook called when a call into user code from another Program has taken the code's Program
    /** Called before the thread enters the Program, without locks; tests delete the Program at this point.  \a cls
        is the class for the code of a class, or nullptr for a function (see QoreSourceProgramHolder::setVariant())
    */
    typedef void (*dbg_source_program_taken_t)(const qore_class_private* cls, QoreProgram* pgm, bool referenced);
    DLLLOCAL static std::atomic<dbg_source_program_taken_t> dbg_source_program_taken;

    //! debug-only hook called when the source Program of the class releases it while it is deleted, before the
    //! release is stored (deleteClassData()); called without locks; tests call the class's code in another thread at
    //! this point (qore#8162)
    typedef void (*dbg_class_release_t)(const qore_class_private* cls, const QoreProgram* pgm);
    DLLLOCAL static std::atomic<dbg_class_release_t> dbg_class_release;
#endif

    //! Keeps the source Program of the class while the thread evaluates member initializers declared in the class
    /** The member initializers of the class are code of its source Program, which another Program's code can create
        an object of the class in (a class inherited or imported by another Program), also after the source Program
        has been deleted; see QoreDeclaringProgramHelper.  A call in the source Program, or into a Program with module
        lifetime, takes neither a reference nor the lock.

        @param h the helper that enters the Program and leaves it when it is destroyed
        @param xsink for the \c PROGRAM-ERROR exception raised if the source Program has been deleted

        @return 0 for OK, -1 if the source Program has been deleted, in which case the initializers must not be
        evaluated
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int enterSourceProgramForInit(QoreDeclaringProgramHelper& h,
            ExceptionSink* xsink) const {
        QoreProgram* p = spgm.load();
        if (p && ((spgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active())
                || p == ::getProgram())) {
            return 0;
        }
        return enterSourceProgramForInitSlow(h, xsink);
    }

    //! the part of enterSourceProgramForInit() for a source Program that is neither current nor has module lifetime
    DLLLOCAL QORE_INTERN_NOINLINE int enterSourceProgramForInitSlow(QoreDeclaringProgramHelper& h,
            ExceptionSink* xsink) const;

    //! returns whether member initializers in the member initialization list are code (see initIsCode())
    /** @return 0 if none is, 1 if only initializers of members declared by the class are, 2 if initializers of
        members declared by a parent class are

        Computed once the list is complete (see addLocalMembersForInit())
    */
    DLLLOCAL int8_t getMemberInitCode() const {
        return getMemberInitState(memberInit()) & QCMI_CODE_MASK;
    }

    //! returns true if no member in the member initialization list has an initializer (qore#7336)
    /** The members of an object of such a class are then created without a value, and no code runs: they need no
        object context (see initMembers())
    */
    DLLLOCAL bool memberInitIsPlain() const {
        return !(getMemberInitState(memberInit()) & QCMI_HAS_INITIALIZER);
    }

    //! the code level of getMemberInitCode() in the state cached in MemberInitGen::code
    static constexpr int8_t QCMI_CODE_MASK = 3;
    //! set in the state cached in MemberInitGen::code if any member in the member initialization list has an
    //! initializer
    static constexpr int8_t QCMI_HAS_INITIALIZER = 4;
    //! set in the state cached in MemberInitGen::code if every class that declares a member initialized with code in
    //! the list had the source Program of the class when the state was computed
    /** A class's source Program is set when it is created and is only cleared, when the Program releases the class
        (deleteClassData()): with the bit set, the thread runs in the Program of every such class if it runs in the
        Program of the class (see memberInitInDeclaringPrograms())
    */
    static constexpr int8_t QCMI_SAME_PGM = 8;

    //! returns the cached state of the member initialization list \a mig: getMemberInitCode() and
    //! QCMI_HAS_INITIALIZER
    DLLLOCAL int8_t getMemberInitState(const MemberInitGen& mig) const {
        int8_t rv = mig.code.load(std::memory_order_relaxed);
        return rv < 0 ? computeMemberInitCode(mig) : rv;
    }

    //! computes and caches the state returned by getMemberInitState() for \a mig
    DLLLOCAL int8_t computeMemberInitCode(const MemberInitGen& mig) const;

    //! returns true if code of this class may call another method than a private method of one of its parent classes
    //! (qore#6798)
    /** True if, for a private method of one of its parent classes, the method of the name that code of this class calls
        on an object of this class is another one (it overrides the private method), or if the hierarchy of the class is
        not known completely; the run-time lookups from the class context of the class then skip such a private method
        when an earlier parent class of the object's class reaches it first.  Computed once, at run time, when the
        hierarchy of the class is known completely: it does not change then; the conservative answer for a hierarchy
        not known completely is not cached
    */
    DLLLOCAL bool runtimeOverridesPrivateParentMethod() const {
        int8_t rv = overrides_private_parent_method.load(std::memory_order_relaxed);
        return rv < 0 ? computeOverridesPrivateParentMethod() : rv;
    }

    //! computes and caches the result of runtimeOverridesPrivateParentMethod()
    DLLLOCAL QORE_INTERN_NOINLINE bool computeOverridesPrivateParentMethod() const;

    //! returns the method that code of the class context calls in place of the public method \a w that a run-time
    //! lookup in this class (the object's class) found with public access, or \a w (qore#6798)
    /** A public method of one of the context's parent classes that the lookup reached first through private
        inheritance, which a caller outside the class hierarchy does not call and which the context's own hierarchy
        overrides, is not called; only possible in a hierarchy with a diamond and a private inheritance edge, which
        this checks first (the lookup with a class context finds such a method with public access when a public path
        reaches its class as well)
    */
    DLLLOCAL const QoreMethod* runtimeCheckPublicContextOverride(const char* nme, const QoreMethod* w,
            ClassAccess& access, const qore_class_private* class_ctx) const {
        return (w && class_ctx && scl && !scl->diamond_free && scl->private_edge && !isClassContext(class_ctx))
            ? runtimeFindPublicContextOverride(nme, w, access, class_ctx)
            : w;
    }

    //! see runtimeCheckPublicContextOverride()
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* runtimeFindPublicContextOverride(const char* nme,
            const QoreMethod* w, ClassAccess& access, const qore_class_private* class_ctx) const;

    //! sets multi_path in each base class that the class's hierarchy reaches through more than one path (qore#6513)
    /** Called once for the class, by computeMemberInitCode(), before its first object's constructors run
    */
    DLLLOCAL void markMultiPathAncestors() const;

    //! returns true if the class is a builtin class or a base class of it, at any level, is one (qore#7039)
    /** The methods that the class inherits from a builtin class run builtin code where the code that created the
        object is not on the stack, as those of an object of a builtin class do; the answer is cached once the class
        is committed
    */
    DLLLOCAL bool isOrHasBuiltinAncestor() const;

    //! initializes the members of an object with the source Programs of their classes entered; see initMembers()
    DLLLOCAL int initMembersEntered(const MemberInitGen& mig, QoreObject& o, bool& need_scan,
            const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const;

    //! returns true if the thread runs in the Program of every class that declares a member initialized with code in
    //! \a mig, with the Program's options (the common case): the initializers then run as the code of the class's
    //! methods would, without entering a Program (see initMembersInDeclaringPrograms())
    /** @param state the state of the list (getMemberInitState()), with code (QCMI_CODE_MASK): 1 if only the class
        declares such members; QCMI_SAME_PGM if all of the classes that do have the class's source Program
    */
    DLLLOCAL bool memberInitInDeclaringPrograms(const MemberInitGen& mig, int8_t state) const;

    //! initializes the members of an object, the initializers of each class run in the class's Program as the code
    //! of its methods runs, whoever creates the object; see initMembers()
    DLLLOCAL int initMembersInDeclaringPrograms(const MemberInitGen& mig, QoreObject& o, bool& need_scan,
            const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const;

    //! enters the class's Program with \a h for its member initializers, as initMembersInDeclaringPrograms() does,
    //! unless the thread runs in it with its options already
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int enterProgramForMemberInit(QoreMemberInitProgramHolder& h, ExceptionSink* xsink) const;

    //! Keeps the source Programs of the classes that declare members initialized with code while they are evaluated
    /** See enterSourceProgramForInit()

        @param h the helper that enters the Programs and leaves them when it is destroyed
        @param spgm_info the source Program of the class, as taken for the frame of the initialization
        @param xsink for the PROGRAM-ERROR exception

        @return 0 for OK, -1 if PROGRAM-ERROR was raised
    */
    DLLLOCAL int enterMemberInitSourcePrograms(const MemberInitGen& mig, QoreDeclaringProgramHelper& h,
            const QoreClassSourceProgramInfo& spgm_info, ExceptionSink* xsink) const;

    //! Releases the source Program of the class, which has been taken from spgm
    /** Releases the strong reference (deref_source_program) or the dependency reference (dep_source_program) that the
        class holds on its source Program, exactly once: the caller has taken the Program from spgm, so no other path
        can release it again (qore#7890)
    */
    DLLLOCAL void releaseSourceProgram(QoreProgram* p, ExceptionSink* xsink) {
        assert(p);
        // the two kinds of reference are mutually exclusive
        assert(!deref_source_program || !dep_source_program);
        if (deref_source_program) {
            p->deref(xsink);
        } else if (dep_source_program) {
            dep_source_program = false;
            p->depDeref();
        }
    }

    /*
    DLLLOCAL int initMembers(QoreObject& o, BCEAList* bceal, ExceptionSink* xsink) const {
        if (scl && scl->initMembers(o, bceal, xsink))
            return -1;

        if (members.empty())
            return 0;

        // ensure class is only initialized once
        if (bceal && bceal->initMembers(cls->getID()))
            return 0;

        SelfInstantiatorHelper sih(&selfid, &o, xsink);

        if (initMembers(o, members.begin(), members.end(), xsink))
            return -1;
        return 0;
    }
    */

    //! returns true if the method is the constructor or the destructor of the class that declares it
    /** user code may not call these methods explicitly; the declaring class can be a base class of the class that
        a method of the name is looked up in (qore#6783)
    */
    DLLLOCAL static bool isConstructorOrDestructor(const QoreMethod& m) {
        const qore_class_private* qc = get(*m.getClass());
        return &m == qc->constructor || &m == qc->destructor;
    }

    //! returns true if the method is the constructor, the destructor or the copy method of the class that declares it
    /** no call reference can be made to these methods, whose variants are not normal method variants (qore#6783)
    */
    DLLLOCAL static bool isNotReferenceable(const QoreMethod& m) {
        return isConstructorOrDestructor(m) || &m == get(*m.getClass())->copyMethod;
    }

    //! returns true if the method is a special lifecycle method (constructor, system constructor, destructor, or copy)
    /** These methods use specialized MethodFunctionBase / MethodVariantBase subclasses rather than
        NormalMethodFunction / MethodVariant and cannot be invoked through normal method-pointer dispatch.
    */
    DLLLOCAL static bool isSpecialLifecycleMethod(const QoreMethod& m) {
        const qore_class_private* qc = get(*m.getClass());
        if (&m == qc->constructor || &m == qc->destructor || &m == qc->copyMethod || &m == qc->system_constructor) {
            return true;
        }
        method_type_e mt = m.getMethodType();
        return mt == MT_Constructor || mt == MT_Destructor || mt == MT_Copy;
    }

    //! refuses an explicit normal/static method-pointer call on a constructor, destructor, copy, pseudo-method, or foreign variant
    /** @return 0 if the method (and optional variant) may be invoked, -1 with ILLEGAL-EXPLICIT-METHOD-CALL or METHOD-ERROR raised
    */
    DLLLOCAL static int checkExplicitMethodCall(const QoreMethod& m, const QoreExternalMethodVariant* variant,
            ExceptionSink* xsink) {
        if (isSpecialLifecycleMethod(m)) {
            xsink->raiseException("ILLEGAL-EXPLICIT-METHOD-CALL",
                "explicit calls to ::%s() methods are not allowed", m.getName());
            return -1;
        }
        if (m.getClass()->isPseudoClass()) {
            xsink->raiseException("METHOD-ERROR",
                "pseudo-method '%s::%s()' cannot be called as a class method",
                m.getClassName(), m.getName());
            return -1;
        }
        if (variant) {
            const AbstractQoreFunctionVariant* av = reinterpret_cast<const AbstractQoreFunctionVariant*>(variant);
            // Check membership in m's variant list first, before dereferencing variant as a MethodVariantBase:
            // this ensures variant is a real variant of m (even for a class imported via Program::importClass(),
            // which creates new QoreMethod objects sharing the source class's variant pointers).
            if (!reinterpret_cast<const QoreFunction*>(m.getFunction())->hasVariant(av)) {
                xsink->raiseException("METHOD-ERROR",
                    "variant does not belong to method '%s::%s()'",
                    m.getClassName(), m.getName());
                return -1;
            }
            const QoreMethod* vm = reinterpret_cast<const MethodVariantBase*>(variant)->method();
            if (vm && isSpecialLifecycleMethod(*vm)) {
                xsink->raiseException("ILLEGAL-EXPLICIT-METHOD-CALL",
                    "explicit calls to ::%s() methods are not allowed", vm->getName());
                return -1;
            }
        }
        return 0;
    }

    //! raises an exception for a call reference to a method that cannot be referenced, and returns -1, or returns 0
    DLLLOCAL static int checkReferenceable(const QoreMethod& m, ExceptionSink* xsink) {
        if (!isNotReferenceable(m)) {
            return 0;
        }
        xsink->raiseException("ILLEGAL-CALL-REFERENCE", "cannot make a call reference to %s::%s(), which is called "
            "only when an object is %s", m.getClassName(), m.getName(),
            !strcmp(m.getName(), "constructor") ? "created" : (!strcmp(m.getName(), "copy") ? "copied" : "deleted"));
        return -1;
    }
    //! returns true if the class exists only in \a pgm, whose code its methods and destructor run in
    /** A class that \a pgm declares (its source Program), or one that a module creates at run time in a namespace of
        \a pgm (with no source Program: its code runs in the Program of its namespace, see
        qore_get_method_pgm_context()); not the copy of a class of another namespace, such as a builtin class (#6791)
    */
    DLLLOCAL bool ownedByProgram(const QoreProgram* pgm) const;

    //! Returns true if the class is owned by \a pgm for a method call that runs in \a pgm
    /** As ownedByProgram(), but false once the source Program has released the class
        (qore_class_private::deleteClassData()): its namespace is destroyed with the Program, possibly in another
        thread, and is not read then, as in qore_get_method_pgm_context() (qore#7543)
    */
    DLLLOCAL bool ownedByProgramForCall(const QoreProgram* pgm) const {
        return !released_spgm_id.load() && ownedByProgram(pgm);
    }

    //! Returns the ID of the Program that cleanup() of an object of the class runs in, or 0 if it has none (qore#9751)
    /** For the classes of thread resources.  The method can be inherited from a class of another Program, such as that
        of a module.  Looked up once for the class: the method and its Program do not change, and an ID is not used
        again, so that it stands for a deleted Program as well.

        @param xsink for the exceptions of a Program that is deleted with the reference held for the lookup
    */
    DLLLOCAL qore_program_id_t getCleanupProgramId(ExceptionSink* xsink) const {
        qore_program_id_t id = cleanup_pgm_id.load(std::memory_order_relaxed);
        return id ? id : findCleanupProgramId(xsink);
    }

    //! the lookup of getCleanupProgramId()
    DLLLOCAL QORE_INTERN_NOINLINE qore_program_id_t findCleanupProgramId(ExceptionSink* xsink) const;

    //! Returns true if this class's namespace belongs to a Program other than \a cur (qore#8207)
    DLLLOCAL bool nsProgramDiffers(const QoreProgram* cur) const;

    //! Fast check for whether getMethodForEval() may need a cross-Program QoreMethodDispatchEntry hand-over (qore#8207)
    DLLLOCAL bool mayNeedCrossProgramDispatchEntry(const QoreProgram* obj_pgm,
            const QoreProgram* explicit_pgm_ctx = nullptr) const {
        const QoreProgram* cur = getProgram();
        if (explicit_pgm_ctx && explicit_pgm_ctx != cur) {
            return true;
        }
        return mayNeedCrossProgramDispatchEntryFrom(cur, obj_pgm);
    }

    //! as mayNeedCrossProgramDispatchEntry() without an explicit Program context, for a caller that has read the
    //! thread's current Program \a cur (getProgram()) already (qore#8163)
    DLLLOCAL bool mayNeedCrossProgramDispatchEntryFrom(const QoreProgram* cur, const QoreProgram* obj_pgm) const {
        // Acquire-load spgm so observing nullptr synchronizes with deleteClassData()'s release-store of
        // released_spgm_id before clearing spgm: a released class (released_spgm_id != 0) must not read the owner
        // of its namespace, whose owning Program may be tearing down concurrently.
        const QoreProgram* s = spgm.load(std::memory_order_acquire);
        if (s && s != cur) {
            return true;
        }
        if (obj_pgm && obj_pgm != cur) {
            return true;
        }
        // Only for classes with no spgm that have not been released (released_spgm_id == 0): check whether
        // the class's namespace belongs to a different Program (matching qore_get_method_pgm_context()); the
        // namespace is not dereferenced (qore#8155)
        return !s && !released_spgm_id.load(std::memory_order_acquire) && hasNamespace() && nsProgramDiffers(cur);
    }

    DLLLOCAL const QoreMethod* getMethodForEval(const char* nme, QoreProgram* pgm,
        const qore_class_private* class_ctx, ExceptionSink* xsink,
        struct QoreMethodDispatchEntry* dispatch_entry = nullptr,
        QoreProgram* explicit_pgm_ctx = nullptr,
        const qore_class_private* fallback_ctx = qore_fallback_current_class()) const;

    //! On a virtual lookup miss only, finds the most-derived concrete normal method overriding a public (concrete or
    //! abstract) method of \a caller_ctx when this class inherits \a caller_ctx (membership by identity, #9344),
    //! honoring public and private overrides in intermediate classes and ignoring private:internal non-overrides (#9773)
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* findHiddenPublicMethod(const char* nme,
        const qore_class_private* caller_ctx, ClassAccess& access) const;

    //! On a virtual lookup miss only, finds the most-derived static method overriding a public static method of
    //! \a caller_ctx when this class inherits \a caller_ctx (membership by identity, #9344), honoring public and
    //! private overrides in intermediate classes and ignoring private:internal non-overrides (#9773)
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* findHiddenPublicStaticMethod(const char* nme,
        const qore_class_private* caller_ctx, ClassAccess& access) const;

    //! Returns true if a call of a method through an object of this class can be made without further checks
    /** True for a class held by its source Program (one pointer test) and for a class with a namespace that no source
        Program has released (two more); otherwise runtimeCheckObjectCallOwner() decides the call.  A source Program
        that is being deleted in another thread is not checked here (a direct call checks it while it holds the Program
        for the lookup).
    */
    DLLLOCAL bool runtimeObjectCallOwnerLive() const {
        // as getMethodForEval(): a source Program first, then a released class before the namespace
        return spgm.load(std::memory_order_acquire) || (hasNamespace() && !released_spgm_id.load(std::memory_order_acquire));
    }

    //! Decides a call of method \a m through an object of this class, as getMethodForEval() decides a direct call
    /** A direct call through the object is refused once the Program that owns the class has been deleted (qore#8098);
        called when runtimeObjectCallOwnerLive() is false

        @return 0 if the call can be made, -1 if not, with PROGRAM-ERROR raised
    */
    DLLLOCAL QORE_INTERN_NOINLINE int runtimeCheckObjectCallOwner(const QoreMethod& m, ExceptionSink* xsink) const;

    //! Decides a call of the method named \a nme through an object of this class, as getMethodForEval() decides a
    //! direct call; called when runtimeObjectCallOwnerLive() is false
    /** @return 0 if the call can be made, -1 if not, with PROGRAM-ERROR raised
    */
    DLLLOCAL QORE_INTERN_NOINLINE int runtimeCheckObjectCallOwner(const char* nme, ExceptionSink* xsink) const;

    //! raises the PROGRAM-ERROR of a call of method \a nme once the Program that owns the class has been deleted
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void raiseDeletedOwnerMethodCall(const char* nme,
            ExceptionSink* xsink) const;

    //! runs \a f in the context of a method lookup of getMethodForEval(), with its checks: with the class's source
    //! Program held and entered, unless the class's Program cannot be used (deleted, released to another Program,
    //! refused to the calling code: an exception is raised in \a xsink and \a f is not called) (qore#8162); defined
    //! and used in QoreClass.cpp only, where it is kept the same as the block of getMethodForEval()
    /** A Program that the isolation of the thread's trusted build refuses is entered without its context and the
        refusal is raised as getMethodForEval() raises it (raiseIsolatedMethodLookup(), qore#8174): \a found tells
        whether the call goes to a method (refused) or to a pseudo-method of <object> (not refused, unless the class
        declares a member of the name); \a f is not called if it was raised
    */
    template <typename F>
    DLLLOCAL void inMethodEvalContext(const char* nme, QoreProgram* pgm, const qore_class_private* class_ctx,
        bool found, ExceptionSink* xsink, F&& f) const;

    //! makes the checks of the context of a method lookup of getMethodForEval() (inMethodEvalContext()) for a call
    //! whose method (\a found) or pseudo-method (not \a found) a call site's cache resolved; returns false with an
    //! exception raised if the call cannot be made
    DLLLOCAL bool enterMethodEvalContext(const char* nme, QoreProgram* pgm, const qore_class_private* class_ctx,
        bool found, ExceptionSink* xsink) const;

    //! returns true if the Program of a method lookup of getMethodForEval() is \a current (getProgram()), the common
    //! case, whose context enterMethodEvalContext() neither checks nor enters: a class whose source Program is the
    //! current one, or a class without one (a builtin class) whose namespace's Program is the current one or none
    DLLLOCAL bool methodEvalContextIsCurrent(const QoreProgram* current) const {
        if (const QoreProgram* source = spgm.load()) {
            return source == current;
        }
        return methodEvalContextNsIsCurrent(current);
    }

    //! as enterMethodEvalContext() for a call of the method \a w that a call site's cache resolved, when the Program
    //! of the lookup is not the current one (methodEvalContextIsCurrent()): the Program is entered with \a entry,
    //! which is handed over to the call that follows as getMethodForEval() hands over the entry of its lookup, so
    //! that the call enters the Program once (qore#8207, qore#8383)
    /** the arguments of the call must be evaluated and released before, so that no other code adopts the entry
    */
    DLLLOCAL bool enterMethodEvalContext(const char* nme, QoreProgram* pgm, const qore_class_private* class_ctx,
        const QoreMethod& w, struct QoreMethodDispatchEntry& entry, ExceptionSink* xsink) const;

    //! the case of methodEvalContextIsCurrent() of a class without a source Program
    DLLLOCAL bool methodEvalContextNsIsCurrent(const QoreProgram* current) const;

    //! keeps the Program entry of a method lookup for the call of the method \a w that follows (activates it), or
    //! releases it if that call does not run in the Program entered (qore#8207)
    /** @param lookup true for getMethodForEval(), whose entry the debug hook of
        dbg_force_keep_next_pending_program_entry() keeps (debug builds)
    */
    DLLLOCAL static void handOverDispatchEntry(struct QoreMethodDispatchEntry& entry, const QoreMethod& w,
        QoreProgram* explicit_pgm_ctx, bool lookup = false);

    //! calls the method \a w of \a self that getMethodForEval() found for \a nme and \a class_ctx, as evalMethod()
    //! calls the method that it finds, without the lookup (a call site's cache, qore#8162)
    /** The checks of evalMethod() that do not depend on the lookup's key are made: a deleted object and a class that
        is not initialized are called by evalMethod(), and the context of the lookup is checked
        (enterMethodEvalContext())
    */
    DLLLOCAL QoreValue evalFoundMethod(const QoreMethod& w, QoreObject* self, const char* nme,
            const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    //! as evalFoundMethod(), as evalMethodGivenArgs() calls the method that it finds (qore#8162)
    DLLLOCAL QoreValue evalFoundMethodGivenArgs(const QoreMethod& w, QoreObject* self, const char* nme,
            QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;

    // allow_abstract = true if only for other languages that have inherited this class and have implemented
    // the abstract methods
    // tmp_args = true if args is a temporary list with one reference, whose values the constructor takes over
    DLLLOCAL QoreObject* execConstructor(ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        const QoreClass* obj_cls = nullptr, bool allow_abstract = false,
        const QoreTypeInfo* object_type_info = nullptr, bool tmp_args = false) const;

    DLLLOCAL QoreObject* execConstructor(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        const QoreClass* obj_cls = nullptr, bool allow_abstract = false,
        const QoreTypeInfo* object_type_info = nullptr, bool tmp_args = false) const;

    template <bool Lexical>
    DLLLOCAL QoreObject* execConstructorImpl(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc,
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        const QoreClass* obj_cls = nullptr, bool allow_abstract = false,
        const QoreTypeInfo* object_type_info = nullptr, bool tmp_args = false) const;

    DLLLOCAL void addBuiltinMethod(const char* mname, MethodVariantBase* variant);
    DLLLOCAL void addBuiltinStaticMethod(const char* mname, MethodVariantBase* variant);
    DLLLOCAL void addBuiltinConstructor(BuiltinConstructorVariantBase* variant);
    DLLLOCAL void addBuiltinDestructor(BuiltinDestructorVariantBase* variant);
    DLLLOCAL void addBuiltinCopyMethod(BuiltinCopyVariantBase* variant);
    DLLLOCAL void setBuiltinSystemConstructor(BuiltinSystemConstructorBase* m);

    DLLLOCAL void execBaseClassConstructor(QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    DLLLOCAL void execBaseClassConstructor(LexicalSemanticPolicy policy, QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL void execBaseClassConstructorImpl(LexicalSemanticPolicy policy, QoreObject* self, BCEAList* bceal, RuntimeConfig& rc,
            ExceptionSink* xsink) const;
    DLLLOCAL QoreObject* execSystemConstructor(QoreObject* self, int code, va_list args) const;
    DLLLOCAL QoreObject* execCopy(QoreObject* old, ExceptionSink* xsink) const;
    DLLLOCAL QoreObject* execCopy(LexicalSemanticPolicy policy, QoreObject* old, ExceptionSink* xsink) const;
    template <bool Lexical>
    DLLLOCAL QoreObject* execCopyImpl(LexicalSemanticPolicy policy, QoreObject* old, ExceptionSink* xsink) const;

    //! Returns true if the class or one of the base classes whose copy methods run declares copy() in Qore code
    /** A class that copies a shared object for sandboxed code needs one (qore#7667; see
        qore_object_private::checkSharedCopy()): a builtin copy method does not count
    */
    DLLLOCAL bool hasUserCopyMethod() const;

    // returns a non-static method if it exists in the local class
    DLLLOCAL QoreMethod* parseFindLocalMethod(const char* nme) {
        hm_method_t::iterator i = hm.find(nme);
        return (i != hm.end()) ? i->second : nullptr;
    }
    // returns a non-static method if it exists in the local class
    DLLLOCAL const QoreMethod* parseFindLocalMethod(const char* nme) const {
        hm_method_t::const_iterator i = hm.find(nme);
        return (i != hm.end()) ? i->second : nullptr;
    }

    DLLLOCAL QoreMethod* parseFindLocalMethod(const std::string& nme) {
        hm_method_t::iterator i = hm.find(nme);
        return (i != hm.end()) ? i->second : nullptr;
    }
    // returns a non-static method if it exists in the local class
    DLLLOCAL const QoreMethod* parseFindLocalMethod(const std::string& nme) const {
        hm_method_t::const_iterator i = hm.find(nme);
        return (i != hm.end()) ? i->second : nullptr;
    }

    // returns any method if it exists in the local class
    DLLLOCAL const QoreMethod* parseFindAnyLocalMethod(const char* nme) const {
        const QoreMethod* m = parseFindLocalMethod(nme);
        return m ? m : parseFindLocalStaticMethod(nme);
    }

    // returns a static method if it exists in the local class
    DLLLOCAL QoreMethod* parseFindLocalStaticMethod(const char* nme) {
        hm_method_t::iterator i = shm.find(nme);
        return (i != shm.end()) ? i->second : nullptr;
    }
    // returns a static method if it exists in the local class
    DLLLOCAL const QoreMethod* parseFindLocalStaticMethod(const char* nme) const {
        hm_method_t::const_iterator i = shm.find(nme);
        return (i != shm.end()) ? i->second : nullptr;
    }

    DLLLOCAL const QoreMethod* parseGetConstructor() const {
        const_cast<qore_class_private*>(this)->initialize();
        if (constructor) {
            return constructor;
        }
        return parseFindLocalMethod("constructor");
    }

    DLLLOCAL void unsetPublicMemberFlag() {
        assert(has_public_memdecl);
        has_public_memdecl = false;
    }

    // This function must only be called from QoreObject
    DLLLOCAL void execMemberNotification(QoreObject* self, const char* mem, ExceptionSink* xsink) const;

    // returns a non-static method if it exists in the local class and has been committed to the class
    /* not inlined (also the const version): inlined in BCList::runtimeFindCommittedMethod() or in the walk of a
       lookup, its hash lookup makes the function save its registers and set up a stack protector before it tests
       whether it searches the hierarchy with a walk, which then costs every lookup of a hierarchy with a diamond
       (qore#6759)
    */
    DLLLOCAL QORE_INTERN_NOINLINE QoreMethod* findLocalCommittedMethod(const char* nme);
    // returns a non-static method if it exists in the local class and has been committed to the class
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* findLocalCommittedMethod(const char* nme) const;

    // returns a static method if it exists in the local class and has been committed to the class
    DLLLOCAL QoreMethod* findLocalCommittedStaticMethod(const char* nme);
    // returns a static method if it exists in the local class and has been committed to the class
    DLLLOCAL const QoreMethod* findLocalCommittedStaticMethod(const char* nme) const;

    DLLLOCAL void finalizeBuiltin(const char* nspath);

    //! returns the namespace path of the path that the class was created with, if that path ends in the class's name
    /** In the form of qore_ns_private::getPath() without the leading \c "::" that the class signature uses, as
        QoreNamespace::addSystemClass() gives it to finalizeBuiltin(); empty for a path without a namespace.

        @return true if the path ends in the class's name after a namespace path (\a nspath is set to it), false if
        not (\a nspath is empty)
    */
    DLLLOCAL bool getCreatedNamespacePath(std::string& nspath) const;

    DLLLOCAL void generateBuiltinSignature(const char* nspath);
    DLLLOCAL void initializeBuiltin();

    //! Raises the error that evalMethod() raises before it evaluates the arguments of a call (issue #5824)
    /** The method looked up by name is private, or there is neither a method, a member holding a call reference,
        a pseudo-method of the "<object>" class nor a methodGate; runs no Qore code.

        @return -1 if the error was raised, 0 if the call can be made
    */
    DLLLOCAL int checkMethodForEval(const QoreObject* self, const char* nme, const qore_class_private* class_ctx,
            ExceptionSink* xsink, bool* found_method = nullptr) const;

    //! The part of checkMethodForEval() after a lookup by name (getMethodForEval()) that found no method
    /** A member holding a call reference, a pseudo-method of the "<object>" class or a methodGate lets the call be
        made; otherwise the error of a missing method is raised.  For a caller that made the lookup itself
        (RunTimeObjectMethodReferenceNode::checkCallBeforeArgs(), qore#8371)

        @return -1 if the error was raised, 0 if the call can be made
    */
    DLLLOCAL int checkMissingMethodForEval(const QoreObject* self, const char* nme,
            const qore_class_private* class_ctx, ExceptionSink* xsink) const;

    //! Returns true if the lookup of a method of the class by name depends only on the class and the class context
    /** The class's source Program is the thread's current Program, which cannot be deleted while the thread runs in
        it, or a module Program within the module lifetime: getMethodForEval() then raises no error for the lifecycle
        of the source Program (see getSourceProgramForCall()), so a method found can be cached
        (QoreCallTargetCheckCache, issue #5824)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeMethodLookupIsStable() const {
        return runtimeMethodLookupIsStable(::getProgram());
    }

    //! runtimeMethodLookupIsStable() with the thread's current Program @a current_pgm, which the caller knows
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeMethodLookupIsStable(const QoreProgram* current_pgm) const {
        QoreProgram* p = spgm.load();
        return p && (p == current_pgm
            || (spgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active()));
    }

    //! Returns true if the check of a call of a method of the class found by name can be cached
    /** As for a stable lookup (runtimeMethodLookupIsStable()), or for a class whose source Program is another one, which
        the lookup enters (qore#8451): the errors that the lifecycle of that Program gives the lookup arise once its
        teardown refuses foreign threads at the end of the process or marks the Program, or once its last reference
        has been released, which all change the method dispatch epoch
        (qore_program_private::waitForTerminationAndClear(), qore_program_private::derefUnregister()), so that a check
        cached while it was alive is not found any more; and the isolation of a trusted build, which can refuse the
        Program, is not active on the thread (see runtimeMethodCheckCacheableSlow()).  A check that is found runs no
        lookup and enters no Program: the call then enters it once, after its arguments, with a lookup of its own that
        raises any error; a check found by a call that runs while the epoch changes raises the error only at the call,
        after the arguments (the benign race of a concurrent teardown; QoreCallTargetCheckCache)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool runtimeMethodCheckCacheable(const QoreProgram* current_pgm) const {
        return runtimeMethodLookupIsStable(current_pgm) || runtimeMethodCheckCacheableSlow();
    }

    //! the part of runtimeMethodCheckCacheable() for a class whose lookup is not stable; out of line
    DLLLOCAL bool runtimeMethodCheckCacheableSlow() const;

    //! calls the named method of the object, resolved at run time
    /** @param pgm_ctx the Program that the call runs in, if not the current Program: a call reference created in
        another Program runs as a direct call there does (see RunTimeObjectMethodReferenceNode::execValue()); a user
        method runs in the Program that defines its class in any case
    */
    DLLLOCAL QoreValue evalMethod(QoreObject* self, const char* nme, const QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreProgram* pgm_ctx = nullptr) const;

    DLLLOCAL QoreValue evalMethod(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreProgram* pgm_ctx = nullptr) const;

    //! as evalMethod() without explicit type arguments, with the caller of the hidden-base fallback of the lookup (see
    //! getMethodForEval())
    /** Functions of their own and not a parameter of evalMethod(): the frame of each caller of evalMethod() holds the
        arguments that do not fit in registers, and each level of a recursion pays for it
    */
    DLLLOCAL QoreValue evalMethodFallback(QoreObject* self, const char* nme, const QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            QoreProgram* pgm_ctx, const qore_class_private* fallback_ctx) const;

    DLLLOCAL QoreValue evalMethodFallback(LexicalSemanticPolicy policy, QoreObject* self, const char* nme,
            const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            QoreProgram* pgm_ctx, const qore_class_private* fallback_ctx) const;

    //! calls method \a w that a lookup by name found for \a self, as evalMethod() calls it
    template <bool Lexical>
    DLLLOCAL QoreValue evalFoundMethod(LexicalSemanticPolicy policy, QoreObject* self, const QoreMethod& w,
            const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, QoreProgram* pgm_ctx) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodImpl(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            QoreProgram* pgm_ctx = nullptr,
            const qore_class_private* fallback_ctx = qore_fallback_current_class()) const;

    //! returns the pseudo-method that evalMethod() calls for a name that is not a method of this class, if the
    //! choice depends only on the class and the class context, otherwise nullptr (qore#8144)
    /** The caller has found no method of the name with getMethodForEval() for \a class_ctx.  A member that can hold
        a call reference is chosen by its value, which can change, and a name without a pseudo-method goes to
        methodGate() or raises an exception: nullptr is returned for both.  The result is stable until the method
        dispatch epoch changes (qore_bump_method_dispatch_epoch()): methods are added and classes destroyed only with
        a new epoch, and the pseudo-methods of objects are builtin and never change
    */
    DLLLOCAL const QoreMethod* getStableMissingMethodPseudoMethod(const char* nme,
            const qore_class_private* class_ctx) const;

    //! calls the pseudo-method \a w, which getStableMissingMethodPseudoMethod() returned, as evalMethod() calls it
    //! for a name that is not a method of the class, without the method lookups (qore#8144)
    DLLLOCAL QoreValue evalStableMissingMethodPseudoMethod(const QoreMethod& w, QoreObject* self, const char* nme,
            const QoreListNode* args, const qore_class_private* class_ctx, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    //! calls the method of the name of an object for builtin code called by code of a class (call_object_method())
    /** As evalMethod() without a class context, except that when that finds no method of the name, a public method
        that the class context of the caller reaches through a \c private:internal parent class of its own, which
        only the code of the class context can follow, is called as a call of it in the caller's code calls it
        (qore#6859), without a class context, so only its public variants can be called.  A method that is not
        public is not called through it, nor a method reached through a \c private (hierarchy) edge, which raises
        \c BASE-CLASS-IS-PRIVATE as before: that edge is also visible to the code of the base classes of the object's
        class, whose dispatchers can take a method name from their input

        @param caller_ctx the class context of the caller, which may access the private declarations of this class
    */
    template <bool Lexical>
    DLLLOCAL QoreValue evalMethodFromCallerImpl(LexicalSemanticPolicy policy, QoreObject* self, const char* nme,
            const QoreListNode* args, const qore_class_private* caller_ctx, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    //! true if the code of \a caller_ctx calls its own method \a nme on an object of this class
    /** a public method of \a caller_ctx with private:internal variants beside its public ones, when this class is
        \a caller_ctx or inherits it, as a call in that code calls it (see runtimeFindCommittedMethodForEval();
        qore#7456)
    */
    DLLLOCAL bool callerCallsOwnMethod(const char* nme, const qore_class_private& caller_ctx) const;

    //! see evalMethodFromCallerImpl()
    DLLLOCAL QoreValue evalMethodFromCaller(QoreObject* self, const char* nme, const QoreListNode* args,
            const qore_class_private* caller_ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;

    //! see evalMethodFromCallerImpl()
    DLLLOCAL QoreValue evalMethodFromCaller(LexicalSemanticPolicy policy, QoreObject* self, const char* nme,
            const QoreListNode* args, const qore_class_private* caller_ctx, RuntimeConfig& rc,
            ExceptionSink* xsink) const;

    //! as evalMethod() by name, with a temporary argument list that the caller owns, whose values the parameters of
    //! a method found take over, as the AST interpreter's call moves its evaluated arguments into the parameters
    //! (issue #5882)
    DLLLOCAL QoreValue evalMethodGivenArgs(QoreObject* self, const char* nme, QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink, QoreProgram* pgm_ctx,
            const qore_class_private* fallback_ctx = qore_fallback_current_class()) const;

    //! Completes a call after getMethodForEval() found no method, while its Program entry is held (qore#10162)
    DLLLOCAL QoreValue evalMissingMethod(QoreObject* self, const char* nme, QoreListNode* args,
            const qore_class_private* class_ctx, RuntimeConfig& rc, ExceptionSink* xsink, bool given) const;

    //! as evalMethod() by name, with method \a w that getMethodForEval() found with \a entry for the call (qore#8395)
    /** The call adopts the Program entry of the lookup (see getMethodForEval()) instead of entering the method's
        Program a second time; a deleted object, which the lookup does not check, is called by name after the entry is
        released, so that the error is raised as by evalMethod().  The caller releases \a entry after the call, before
        \a args, if the call did not adopt it.
    */
    DLLLOCAL QoreValue evalResolvedMethod(QoreObject* self, const char* nme, const QoreMethod& w,
            struct QoreMethodDispatchEntry& entry, const QoreListNode* args, const qore_class_private* class_ctx,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    //! as evalMethodGivenArgs() by name, with method \a w that getMethodForEval() found with \a entry for the call
    /** see evalResolvedMethod() (qore#8395)
    */
    DLLLOCAL QoreValue evalResolvedMethodGivenArgs(QoreObject* self, const char* nme, const QoreMethod& w,
            struct QoreMethodDispatchEntry& entry, QoreListNode* args, const qore_class_private* class_ctx,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalMethodGate(QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalMethodGate(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink) const;

    template <bool Lexical>
    //! @param given_args true if @a args is an evaluated list whose reference the call takes over (the caller gives
    //! it), which then needs no copy
    DLLLOCAL QoreValue evalMethodGateImpl(LexicalSemanticPolicy policy, QoreObject* self, const char* nme, const QoreListNode* args, ExceptionSink* xsink,
            bool given_args = false) const;

    //! returns a reference to the call reference or closure that the member of the name holds, if any
    /** as a call of a method that the class does not have calls it (qore_class_private::evalMethod())
    */
    DLLLOCAL QoreValue getMemberCode(QoreObject* self, const char* nme, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const;

    DLLLOCAL static const QoreMethod* doParseMethodAccess(const QoreMethod* m, const qore_class_private* class_ctx);

    DLLLOCAL static const QoreMethod* doMethodAccess(const QoreMethod* m, ClassAccess ma, const qore_class_private* class_ctx) {
        assert(m);
        return ((ma == Public) || ((ma == Private && class_ctx))) ? m : nullptr;
    }

    DLLLOCAL static const QoreMethod* doMethodAccess(const QoreMethod* m, ClassAccess& access, ClassAccess ma) {
        assert(m);

        if (ma >= Internal)
            m = nullptr;
        else if (access < ma)
            access = ma;

        return m;
    }

    DLLLOCAL const QoreMethod* doRuntimeMethodAccess(const QoreMethod* m, ClassAccess& access, ClassAccess ma, const qore_class_private* class_ctx) const {
        assert(m);

        if (ma > Public) {
            // a private:internal method only for its own class, by identity (qore#7036); a private method of a class
            // that trusted code declared is private:internal for the code of a class that sandboxed code declared
            // (qore#6843)
            if (ma >= Internal ? (!class_ctx || !sameClass(*class_ctx))
                    : (class_ctx && class_ctx->sandbox_ctx && sandboxDeniesPrivateAccess(this, class_ctx))) {
                return nullptr;
            }
            if (access < ma) {
                access = ma;
            }
        }

        return m;
    }

    // performs class initialization; find a static method in the class hierarchy at parse time; inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindNormalMethod(const char* mname, const qore_class_private* class_ctx);

    // performs class initialization; find a static method in the class hierarchy at parse time; inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindStaticMethod(const char* mname, const qore_class_private* class_ctx);

    // performs class initialization; finds a non-static method in the class hierarchy at parse time, optionally initializes classes
    DLLLOCAL const QoreMethod* parseFindNormalMethodIntern(const char* mname, const qore_class_private* class_ctx);

    // performs class initialization; finds a static method in the class hierarchy at parse time, optionally initializes classes
    DLLLOCAL const QoreMethod* parseFindStaticMethodIntern(const char* mname, const qore_class_private* class_ctx);

    DLLLOCAL const QoreMethod* parseResolveSelfMethodIntern(const QoreProgramLocation* loc, const char* nme,
            const qore_class_private* class_ctx);

    //! returns the method that code of the class context calls in place of the method \a m found by a parse-time
    //! lookup (qore#6759)
    /** A private method of a class whose private declarations the class context cannot access cannot be called
        there: the method returned is the first method of the name that the class context can call, as the run-time
        lookups find it (runtimeFindContextCallableCommittedMethod()), or \a m if there is none
    */
    DLLLOCAL const QoreMethod* parseCheckContextCallableMethod(const char* nme, const QoreMethod* m,
            const qore_class_private* class_ctx, bool is_static) {
        if (parseContextMayNotCall(m, class_ctx)) {
            return parseFindContextCallableMethod(nme, m, class_ctx, is_static);
        }
        // a public method found through private inheritance in a hierarchy with a diamond (qore#6798)
        return (m && class_ctx && scl && !scl->diamond_free && !isClassContext(class_ctx))
            ? parseFindContextPublicOverride(nme, m, class_ctx, is_static)
            : m;
    }

    //! returns the method that code of the class context calls in place of the public method \a m found by a
    //! parse-time lookup through private inheritance, or \a m (qore#6798)
    /** A public method of one of the context's parent classes that the class context's own hierarchy overrides, and
        which a caller outside the class hierarchy does not call (the lookup through the public paths finds another
        method or none), is skipped as a private method that it overrides; not inlined: called only for a lookup in
        a hierarchy with a diamond from the class context of another class
    */
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* parseFindContextPublicOverride(const char* nme,
            const QoreMethod* m, const qore_class_private* class_ctx, bool is_static);

    //! returns true if \a m is a private method of another class than the class context, which the class context
    //! may not be able to call (see parseContextCannotCall())
    /** The class of the method is the class context also when it is another copy of its declaration, as at run time
        (isClassContext())
    */
    DLLLOCAL static bool parseContextMayNotCall(const QoreMethod* m, const qore_class_private* class_ctx) {
        return m && class_ctx && m->getAccess() == Private
            && !qore_class_private::get(*m->getClass())->isClassContext(class_ctx);
    }

    //! returns true if \a m is a private method that the class context cannot call at parse time (qore#6759)
    DLLLOCAL static bool parseContextCannotCall(const QoreMethod* m, const qore_class_private* class_ctx) {
        return parseContextMayNotCall(m, class_ctx) && !parseCheckPrivateClassAccess(*m->getClass(), class_ctx);
    }

    //! see parseCheckContextCallableMethod()
    DLLLOCAL const QoreMethod* parseFindContextCallableMethod(const char* nme, const QoreMethod* m,
            const qore_class_private* class_ctx, bool is_static);

    //! Returns true if the class context is this class: this class itself or another copy of its declaration
    /** A class imported into another Program is a copy of its class with the same class ID (sameDeclaration()); the
        code of its methods runs with the class context of the class that it was parsed in, also for an object of the
        copy, which is the context of the copy for its private:internal parent classes and members (qore#6671)
    */
    DLLLOCAL bool isClassContext(const qore_class_private* class_ctx) const {
        return class_ctx == this || (class_ctx && class_ctx->classID == classID);
    }

    // returns a non-static method if it exists in class hierarchy and has been committed to the class
    // class_ctx is only set if it is present and accessible, so we only need to check for internal access here
    DLLLOCAL const QoreMethod* runtimeFindCommittedStaticMethodIntern(const char* nme, ClassAccess& access,
            const qore_class_private* class_ctx) const {
        const QoreMethod* m = findLocalCommittedStaticMethod(nme);
        if (m &&
            (isClassContext(class_ctx) || doRuntimeMethodAccess(m, access, m->getAccess(), class_ctx))) {
            return m;
        }
        if (!scl) {
            return nullptr;
        }
        // access already checked in subclasses, do not need to check again
        return scl->runtimeFindCommittedStaticMethod(nme, access, class_ctx, isClassContext(class_ctx));
    }

    // returns a non-static method if it exists in class hierarchy and has been committed to the class
    // class_ctx is only set if it is present and accessible, so we only need to check for internal access here
    DLLLOCAL const QoreMethod* runtimeFindCommittedMethodIntern(const char* nme, ClassAccess& access,
            const qore_class_private* class_ctx) const {
        const QoreMethod* m = findLocalCommittedMethod(nme);
        //printd(5, "qore_class_private::runtimeFindCommittedMethodIntern(%s) '%s' class_ctx: %p '%s' FIRST m: %p\n",
        //    nme, name.c_str(), class_ctx, class_ctx ? class_ctx.name.c_str() : "n/a", m);
        if (m &&
            (isClassContext(class_ctx) || doRuntimeMethodAccess(m, access, m->getAccess(), class_ctx))) {
            return m;
        }
        if (!scl) {
            return nullptr;
        }
        // access already checked in subclasses, do not need to check again
        return scl->runtimeFindCommittedMethod(nme, access, class_ctx, isClassContext(class_ctx));
    }

    DLLLOCAL const QoreMethod* runtimeFindCommittedStaticMethod(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const;

    DLLLOCAL const QoreMethod* runtimeFindCommittedMethod(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const;

    //! finds the method of the name that a call on an object of the class calls
    /** As runtimeFindCommittedMethod(), except that a private method of this class (the object's class) found with
        a class context does not raise \a access (qore#6759)
    */
    DLLLOCAL const QoreMethod* runtimeFindCommittedMethodForEval(const char* nme, ClassAccess& access,
        const qore_class_private* class_ctx) const;

    //! returns the method of the name that a caller outside the class hierarchy calls, or nullptr if there is none
    /** The first public normal method, otherwise the first public static method, of the class or of a parent class
        reached through public inheritance only, as the parse-time lookups without a class context find it: a
        private method, and the methods of a privately inherited class, are skipped (qore#6704).  A private method
        overrides the methods of the name of the parent classes of its class, which are not returned in its place
        (qore#6062).  Called by the run-time lookups when the method that they found first cannot be called by such
        a caller

        @param nme the name of the method
        @param mask the kinds of methods searched: QCCM_NORMAL and / or QCCM_STATIC
    */
    DLLLOCAL const QoreMethod* runtimeFindPublicCommittedMethod(const char* nme,
            int mask = QCCM_NORMAL | QCCM_STATIC) const;

    //! returns the method of the name that code of the class context calls, or nullptr if there is none
    /** As runtimeFindCommittedMethodIntern() or runtimeFindCommittedStaticMethodIntern() (\a is_static), but a
        private method of a class whose private declarations the class context cannot access (a method of another
        parent class of the object's class than those of the class context's hierarchy) is skipped: it cannot be
        called there.  Such a method overrides the methods of the name of the parent classes of its class, which are
        not returned in its place (as for a caller outside the class hierarchy; qore#6062).  Called by the run-time
        lookups when the method that they found first cannot be called from the class context (qore#6759)

        @param nme the name of the method
        @param access set to the access of the method returned and of the path to it
        @param class_ctx the class context of the call, which can access the private declarations of this class
        @param is_static true to search for a static method, false for a normal method
    */
    DLLLOCAL const QoreMethod* runtimeFindContextCallableCommittedMethod(const char* nme, ClassAccess& access,
            const qore_class_private* class_ctx, bool is_static) const;

    //! returns the method of the name that a run-time lookup calls when the method \a w that it found has an access
    //! that is not public (\a access), or \a w if no other method is called in its place
    /** Without a class context, the method that a caller outside the class hierarchy can call
        (runtimeFindPublicCommittedMethod(); qore#6704); with a class context, the method that the class context can
        call when \a w is a private method that it cannot call (runtimeFindContextCallableCommittedMethod();
        qore#6759).  Not inlined: called only for a method found with an access that is not public

        @param nme the name of the method
        @param w the method found by the lookup
        @param access the access of the lookup; set to the access of the method returned if it is not \a w
        @param class_ctx the class context of the call, if it can access the private declarations of this class
        @param mask the kinds of methods searched: QCCM_NORMAL and / or QCCM_STATIC
    */
    DLLLOCAL const QoreMethod* runtimeFindCallableCommittedMethod(const char* nme, const QoreMethod* w,
            ClassAccess& access, const qore_class_private* class_ctx, int mask = QCCM_NORMAL | QCCM_STATIC) const;

    //! raises the error of a call from outside the class hierarchy of the method \a w, which it cannot call, and
    //! returns nullptr
    /** Not inlined: called only when no method of the name can be called from outside the class hierarchy
        (getMethodForEval())
    */
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* raiseInaccessibleMethodError(const char* nme, const QoreMethod* w,
            ExceptionSink* xsink) const;

    //! decides a method lookup of getMethodForEval() in a Program that the isolation of the thread's trusted build
    //! refuses, and returns nullptr
    /** Not inlined: called only in a trusted build that a tenant called, for an object of a class of another tenant.
        Raises the isolation error unless the call goes to a pseudo-method of \c <object> (no method was found and no
        member of the name is declared in the class, which the call could call instead), which runs in the caller's
        context as the operators on the object do (qore#8174).

        @param nme the method name
        @param lookup_pgm the Program refused
        @param class_ctx the class context of the call
        @param found true if the lookup found a method of the name
        @param xsink for the isolation error
    */
    DLLLOCAL QORE_INTERN_NOINLINE const QoreMethod* raiseIsolatedMethodLookup(const char* nme, QoreProgram* lookup_pgm,
            const qore_class_private* class_ctx, bool found, ExceptionSink* xsink) const;

    //! returns true if code of the class context can call a method of the method \a m found by a run-time lookup
    /** A method whose variants are all private needs a class context that can access the private declarations of
        the method's class (qore#6759); a private:internal method is only found from its own class
    */
    DLLLOCAL static bool runtimeContextCanCallMethod(const QoreMethod& m, const qore_class_private* class_ctx);

    DLLLOCAL const QoreMethod* runtimeFindAnyCommittedMethod(const char* nme) const {
        ClassAccess access = Public;
        const qore_class_private* class_ctx = this;
        const QoreMethod* m = runtimeFindCommittedMethodIntern(nme, access, class_ctx);
        if (!m) {
            // check for special methods
            if (!strcmp(nme, "constructor"))
                return constructor;
            if (!strcmp(nme, "destructor"))
                return destructor;
            if (!strcmp(nme, "copy"))
                return copyMethod;
            if (!strcmp(nme, "methodGate"))
                return methodGate;
            if (!strcmp(nme, "memberGate"))
                return memberGate;
            if (!strcmp(nme, "memberNotification"))
                return memberNotification;
        }
        return m;
    }

    DLLLOCAL const QoreMethod* findMethod(const char* nme, ClassAccess& access) const {
        CurrentProgramRuntimeParseContextHelper pch;
        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !runtimeCheckPrivateClassAccess(class_ctx))
            class_ctx = nullptr;
        return runtimeFindCommittedMethod(nme, access, class_ctx);
    }

    DLLLOCAL bool runtimeHasCallableMethod(const char* m, int mask) const;

    //! returns the static method of the name that code of the class context \a class_ctx calls, as a static method
    //! call in that code finds it (qore#7207)
    /** A caller without a class context (\a class_ctx is nullptr: code outside the class hierarchy) calls the first
        public static method of the name reached through public edges, so that an inaccessible private method of a
        parent class is skipped for the method of a later parent class (qore#6704); if it cannot call any, an exception
        is raised.  Code of a class context calls the method that it can call (qore#6759), or else the method found
        first, whose call then raises the error of the variants.

        @return the method, or nullptr if the class has no static method of the name or if an exception was raised
    */
    DLLLOCAL const QoreMethod* runtimeFindCallableStaticMethod(const char* nme, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const;

    DLLLOCAL void execDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const;

    //! returns true if the default destructor of the class releases its private data when the class's turn comes
    /** False for a class with a destructor of its own, and for a class whose private data is released after all the
        destructors of the object (QoreClass::setReleasePrivateDataAfterDestructors(), qore#8753)
    */
    DLLLOCAL bool defaultDestructorReleasesPrivateData() const {
        assert(!destructor || !release_private_data_after_dtors.load(std::memory_order_relaxed));
        return !destructor && !release_private_data_after_dtors.load(std::memory_order_relaxed);
    }

    //! Runs the destructor of the class as a base class; \a budgets are the budgets of the object's parts, or nullptr
    DLLLOCAL void execBaseClassDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink,
            QoreObjectDestructorBudgets* budgets = nullptr) const;

    DLLLOCAL void execBaseClassSystemDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL bool execBaseClassCopy(QoreObject* self, QoreObject* old, RuntimeConfig& rc, ExceptionSink* xsink) const;
    DLLLOCAL bool execBaseClassCopy(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
        RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL int parseInit();
    DLLLOCAL void parseWarnAmbiguousOverloads();

    //! raises a parse exception if the class's resolution of a parent class's final method does not reach it
    /** See MethodFunctionBase::checkFinalResolution() (issue #5591).

        @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int parseCheckFinalHierarchy() const;
    DLLLOCAL int parseCheckOverrideHierarchy() const;

    //! checks that no generic class is inherited with different type arguments through the parent classes (qore#6027)
    /** The members of a generic class that is inherited through two paths belong to one parent, so its type
        arguments must be the same through both; returns -1 if a parse error was raised
    */
    DLLLOCAL int parseCheckGenericParentInstantiations() const;

    //! Checks that the variants that a call typed against a parent class can select return compatible types
    /** See MethodFunctionBase::checkReturnTypeResolution() (issue #5838).
    */
    DLLLOCAL int parseCheckReturnTypeHierarchy() const;
    DLLLOCAL int parseResolveHierarchy();
    DLLLOCAL void parseResolveClassMembers();
    //! resolves the abstract methods of the class and of its parent classes
    /** Builds the inheritance lists of the methods again if a parent class created a method by resolving an abstract
        method (parseUpdateAbstractAncestors()), then checks the return types of the hierarchy again if variants were
        installed here or in an uncommitted parent class (abstract_dispatch_changed; qore#7425).

        @return true if resolution changed method dispatch in this uncommitted hierarchy (abstract_dispatch_changed
        for an uncommitted class)
    */
    DLLLOCAL bool parseResolveAbstract();
    //! builds the inheritance lists of the class's methods again if a parent class has created a method by resolving
    //! an abstract method since they were built (qore#7307)
    /** Called when the abstract methods of the parent classes have been resolved, before the class's own: the lists
        are built when the hierarchy is initialized, before abstract methods are resolved, so that the method that
        resolving an abstract method creates in a parent class would be missing from the lists of its subclasses.

        @param aot true for a class loaded from compiled code: the lists of all of its methods except the
        constructor, destructor and copy method were built (QoreAOTBinaryDeserializer::commitClassesPrepare()),
        otherwise those of its new methods except the special ones, as in initializeHierarchy()
    */
    DLLLOCAL void parseUpdateAbstractAncestors(bool aot);
    //! runtime version of parseUpdateAbstractAncestors() for classes created dynamically (AbstractMethodMap::
    //! runtimeInit())
    DLLLOCAL void runtimeUpdateAbstractAncestors();
    DLLLOCAL void parseCommit();
    DLLLOCAL void parseCommitRuntimeInit(ExceptionSink* xsink);
    DLLLOCAL void parseRollback(ExceptionSink* xsink);
    //! adds a user method variant; a method that it creates gets the given declaration sequence number, if any
    /** \a decl_seq is given by the loader of an AOT image: the image records the declaration order of each method,
        as the loader creates the methods in the order of the method maps (issue #7169)
    */
    DLLLOCAL int addUserMethod(const char* mname, MethodVariantBase* f, bool n_static, int64_t decl_seq = -1);
    DLLLOCAL void addLocalMembersForInit();
    //! adds the members of the class itself to the member initialization list \a l
    DLLLOCAL void addLocalMembersForInit(member_init_list_t& l) const;

    DLLLOCAL QoreValue evalPseudoMethod(const QoreValue n, const char* name, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalPseudoMethod(LexicalSemanticPolicy policy, const QoreValue n, const char* name, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalPseudoMethodImpl(LexicalSemanticPolicy policy, const QoreValue n, const char* name, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalPseudoMethod(const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
            const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalPseudoMethod(LexicalSemanticPolicy policy, const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
            const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalPseudoMethodImpl(LexicalSemanticPolicy policy, const QoreMethod* m, const AbstractQoreFunctionVariant* variant,
            const QoreValue n, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL const QoreMethod* runtimeFindPseudoMethod(const QoreValue n, const char* nme,
            ExceptionSink* xsink) const {
        const QoreMethod* w;

        const qore_class_private* class_ctx = runtime_get_class_if_any();
        if (class_ctx && !runtimeCheckPrivateClassAccess(class_ctx)) {
            class_ctx = nullptr;
        }
        ClassAccess access;
        if (!(w = runtimeFindCommittedMethod(nme, access, class_ctx))) {
            qore_type_t t = n.getType();
            // throw an exception
            if (t == NT_OBJECT) {
                const char* cname = n.get<const QoreObject>()->getClassName();
                xsink->raiseException("METHOD-DOES-NOT-EXIST", "no method %s::%s() or pseudo-method %s::%s() is " \
                    "available", cname, nme, name.c_str(), nme);
            } else {
                xsink->raiseException("PSEUDO-METHOD-DOES-NOT-EXIST", "no pseudo method <%s>::%s() has been defined",
                    n.getTypeName(), nme);
            }
            return nullptr;
        }

        return w;
    }

    DLLLOCAL bool parseCheckPrivateClassAccess(const qore_class_private* qc = parse_get_class_priv()) const;
    //! Returns true if \a opc is this class or an accessible subclass of this class (qore#9344)
    DLLLOCAL bool parseCheckSelfClassAccess(const qore_class_private* opc) const;
    //! Returns true if this class or any resolved ancestor has an unresolved base class (qore#9344)
    DLLLOCAL bool parseHasUnresolvedBase() const;
    DLLLOCAL bool runtimeCheckPrivateClassAccess(const qore_class_private* qc = runtime_get_class()) const;
    //! Returns true if \a qc is this class or an accessible subclass of this class at runtime (qore#9344)
    DLLLOCAL bool runtimeCheckSelfClassAccess(const qore_class_private* qc = runtime_get_class()) const;
    //! Returns true if \a qc is this class or derives from this class through any inheritance edge (qore#9344)
    DLLLOCAL bool runtimeCheckSelfClassMembership(const qore_class_private* qc = runtime_get_class()) const;

    // this = class to find in "oc"
    DLLLOCAL qore_type_result_e parseCheckCompatibleClass(const qore_class_private& oc) const {
        bool may_not_match = false;
        return parseCheckCompatibleClass(oc, may_not_match);
    }
    DLLLOCAL qore_type_result_e parseCheckCompatibleClass(const qore_class_private& oc, bool& may_not_match) const;
    DLLLOCAL qore_type_result_e parseCheckCompatibleClassIntern(const qore_class_private& oc, bool& may_not_match) const;
    // this = class to find in "oc"
    DLLLOCAL qore_type_result_e runtimeCheckCompatibleClass(const qore_class_private& oc) const;
    DLLLOCAL qore_type_result_e runtimeCheckCompatibleClassIntern(const qore_class_private& oc) const;

    //! finds the given class anywhere in the hierarchy regardless of access permissions or location
    /** The hierarchy is walked iteratively (see BCList::findInHierarchy()).  For the parse-time checks of a hierarchy
        (a class that inherits itself, a duplicate base class), which compare the classes with equal(): they only raise
        parse errors, never give access
    */
    DLLLOCAL const QoreClass* findInHierarchy(const qore_class_private& qc) {
        if (equal(qc)) {
            return cls;
        }
        return scl ? scl->findInHierarchy(qc) : nullptr;
    }

    DLLLOCAL const QoreClass* getClassIntern(qore_classid_t cid, ClassAccess& n_access, bool toplevel) const {
        if (cid == classID)
            return cls;
        return scl ? scl->getClass(cid, n_access, toplevel) : nullptr;
    }

    DLLLOCAL const QoreClass* getClass(const qore_class_private& qc, ClassAccess& n_access) const {
        n_access = Public;
        return getClassIntern(qc, n_access, true);
    }

    //! returns this class or the class of its hierarchy that is \a qc as a type (equal()), if any
    /** For the type compatibility of an object with a class (casts, the class of the object of a call of a base
        class's method, the receiver of a call reference): classes of different Programs with the same name and
        signature are the same type.  The checks that give private access use getAccessClassIntern() (qore#7036)
    */
    DLLLOCAL const QoreClass* getClassIntern(const qore_class_private& qc, ClassAccess& n_access,
            bool toplevel) const {
        if (equal(qc)) {
            return cls;
        }

#ifdef DEBUG_1
        if (qc.name == name) {
            QoreString lh, rh;
            hash.toString(lh);
            qc.hash.toString(rh);
            printd(5, "qore_class_private::getClassIntern() this: %p '%s' != '%s' scl: %p (hash: %s qc.hash: %s)\n",
                this, name.c_str(), qc.name.c_str(), scl, lh.getBuffer(), rh.getBuffer());
        }
#endif

        return scl ? scl->getClass(qc, n_access, toplevel) : nullptr;
    }

    //! returns this class or the class of its hierarchy that is \a qc for private access, if any (qore#7036)
    /** As getClassIntern(const qore_class_private&, ...), but the classes are compared with sameClass(), never by
        their name and signature: used by the checks that give private access (runtimeCheckPrivateClassAccess(),
        parseCheckPrivateClassAccess() and the checks of the class context of a member)
    */
    DLLLOCAL const QoreClass* getAccessClassIntern(const qore_class_private& qc, ClassAccess& n_access,
            bool toplevel) const {
        if (sameClass(qc)) {
            return cls;
        }
        return scl ? scl->getAccessClass(qc, n_access, toplevel) : nullptr;
    }

    //! as getClass(const qore_class_private&, ClassAccess&), for private access (getAccessClassIntern())
    DLLLOCAL const QoreClass* getAccessClass(const qore_class_private& qc, ClassAccess& n_access) const {
        n_access = Public;
        return getAccessClassIntern(qc, n_access, true);
    }

    DLLLOCAL const QoreClass* parseGetClassIntern(const qore_class_private& qc, ClassAccess& n_access,
            bool toplevel) const {
        // check hashes if names are the same
        // FIXME: check fully-qualified namespace name
        if (parseEqual(qc))
            return cls;

#ifdef DEBUG_SKIP
        if (qc.name == name) {
            printd(5, "qore_class_private::parseGetClassIntern() this: %p '%s' != '%s' scl: %p\n", this, name.c_str(),
                qc.name.c_str(), scl);
            parseShowHashes();
            qc.parseShowHashes();
        }
#endif

        return scl ? scl->parseGetClass(qc, n_access, toplevel) : nullptr;
    }

    //! returns true if \a qc is a type of this class's hierarchy, through any edge (equal(); see getClassIntern())
    DLLLOCAL bool inHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
        if (equal(qc)) {
            return cls;
        }

        return scl ? scl->inHierarchy(qc, n_access) : false;
    }

    DLLLOCAL bool inHierarchyStrict(const qore_class_private& qc, ClassAccess& n_access) const {
        if (strictEqual(qc)) {
            return cls;
        }

        return scl ? scl->inHierarchyStrict(qc, n_access) : false;
    }

    //! returns true if \a qc is this class or a class of its hierarchy, through any edge, by identity (sameClass();
    //! qore#7036)
    DLLLOCAL bool inAccessHierarchy(const qore_class_private& qc, ClassAccess& n_access) const {
        if (sameClass(qc)) {
            return true;
        }

        return scl ? scl->inAccessHierarchy(qc, n_access) : false;
    }

    //! returns the class of a method in the hierarchy of the class of an object that the method is bound to, or
    //! nullptr if the object's class is not or does not inherit the method's class (qore#7036)
    /** A method of a class runs on an object only if the object's class is the method's class or inherits it, by
        identity (getAccessClassIntern()): the method's code has the private access of its class to the object, which
        another class with the same name and signature must not get.  For the calls of a method named with its class
        (a call reference of a method of the object, a qualified call of a method of a base class, a background call)

        A class that the object's class reaches only through a \c private:internal parent class of a class of its
        hierarchy is the method's class for the code of that class (\a class_ctx), which calls the methods of its
        \c private:internal parent classes on the objects of its subclasses directly (qore#6859); see
        getContextBoundMethodClass()

        @param obj_cls the class of the object
        @param mcls the class of the method
        @param priv set to true if the method's class is inherited privately
        @param class_ctx the class context of the code that binds the method, if any
    */
    DLLLOCAL static const QoreClass* getBoundMethodClass(const QoreClass& obj_cls, const QoreClass& mcls, bool& priv,
            const qore_class_private* class_ctx = nullptr) {
        ClassAccess access = Public;
        const QoreClass* rv = obj_cls.priv->getAccessClassIntern(*mcls.priv, access, true);
        if (!rv && class_ctx) {
            return getContextBoundMethodClass(obj_cls, mcls, priv, *class_ctx);
        }
        priv = access > Public;
        return rv;
    }

    //! returns the class of a method that the code of the class context binds to an object through a
    //! \c private:internal parent class of the class context, or nullptr if there is none (qore#6859)
    /** The class context must be the object's class or a class of its hierarchy, by identity (getAccessClassIntern();
        qore#7036), and the method's class a class of the hierarchy of the class context, which reaches its own
        \c private:internal parent classes, as the run-time method lookups follow the \c private:internal edges of
        the class context only (InternalEdgeCutForContext).  Not inlined: called only when the method's class is not
        a class of the object's hierarchy otherwise

        @param obj_cls the class of the object
        @param mcls the class of the method
        @param priv set to true: the method's class is inherited privately
        @param class_ctx the class context of the code that binds the method
    */
    DLLLOCAL static QORE_INTERN_NOINLINE const QoreClass* getContextBoundMethodClass(const QoreClass& obj_cls,
            const QoreClass& mcls, bool& priv, const qore_class_private& class_ctx);

#ifdef DEBUG_SKIP
    DLLLOCAL void parseShowHash() const {
        QoreString ch, ph;
        hash.toString(ch);
        printd(5, " + %p %s committed: %s\n", this, name.c_str(), ch.getBuffer());
    }
#endif

    DLLLOCAL bool parseCheckEqualHash(const qore_class_private& qc) const {
#ifdef DEBUG_SKIP
        printd(5, "qore_class_private::parseCheckEqualHash() %s == %s\n", name.c_str(), qc.name.c_str());
        parseShowHash();
        qc.parseShowHash();
#endif
        return hash == qc.hash;
    }

    DLLLOCAL bool strictEqual(const qore_class_private& qc) const {
        if (&qc == this) {
            return true;
        }

        if (qc.classID == classID || (qc.name == name && qc.hash == hash)) {
            return true;
        }

        return false;
    }

    //! Returns true if \a a and \a b are the same class declaration: the same class, or copies of it
    /** A class imported into another Program (Program::importClass()) is a copy with its own QoreClass but the class ID
        of the original; the type parameters in the signatures of its methods are those of the original
        (QoreTypeParameterTypeInfo::getOwnerClass()), so the owner of a type parameter is matched with this test, not
        by address (issue #5763).  An import copy made for injection is a copy of its source and so the same declaration as
        the source; unlike equal(), the class that an injected class replaces and classes with the same name and hash are
        not the same declaration.
    */
    DLLLOCAL static bool sameDeclaration(const QoreClass* a, const QoreClass* b) {
        return a == b || (a && b && a->priv->classID == b->priv->classID);
    }

    //! Returns true if \a qc is this class, a copy of its declaration or a class with the same name and signature
    /** The type compatibility of classes (the class of a value for a declared type, casts and the calls of a base
        class's methods on an object): the same declaration loaded in two Programs (an included source parsed by each
        of them, for example) is the same type.  The signature of a user class includes the path of its namespace, so
        that classes with the same name and declarations in different namespaces are different types (qore#7397).
        Never used to give private access, which a class with the name and the signature of another class (a
        look-alike, which any code that sees the declaration of the class can declare) must not get: see sameClass()
        (qore#7036)
    */
    DLLLOCAL bool equal(const qore_class_private& qc) const {
        if (&qc == this) {
            return true;
        }

        if (qc.classID == classID || (qc.name == name && qc.hash == hash)) {
            return true;
        }

        if (injectedClass && injectedClass->equal(qc)) {
            return true;
        }

        if (qc.injectedClass && equal(*qc.injectedClass)) {
            return true;
        }

        return false;
    }

    //! Returns true if \a qc is this class for private access: this class, a copy of its declaration or a class
    //! related to it by injection (qore#7036)
    /** A copy of the declaration (a class imported into another Program with Program::importClass(), also for
        injection) has the class ID of its source; an injected class and the class that it replaces (injectedClass)
        are related by Program::importClass() with injection, which needs PO_ALLOW_INJECTION in the target Program.
        Unlike equal(), two classes with the same name and signature are not the same class here, so that a class
        cannot get the private access of another class by declaring its name and its declarations
    */
    DLLLOCAL bool sameClass(const qore_class_private& qc) const {
        if (&qc == this || qc.classID == classID) {
            return true;
        }

        // a class is never injected in place of itself (also not by a damaged AOT image)
        if (injectedClass && injectedClass != this && injectedClass->sameClass(qc)) {
            return true;
        }

        if (qc.injectedClass && qc.injectedClass != &qc && sameClass(*qc.injectedClass)) {
            return true;
        }

        return false;
    }

    //! as equal(), at parse time: the type compatibility of classes, never private access (see sameClass())
    DLLLOCAL bool parseEqual(const qore_class_private& qc) const {
        if (&qc == this)
            return true;

        if (qc.classID == classID || (qc.name == name && parseCheckEqualHash(qc)))
            return true;

        if (injectedClass && injectedClass->parseEqual(qc))
            return true;

        if (qc.injectedClass && parseEqual(*qc.injectedClass))
            return true;

        return false;
    }

    DLLLOCAL const QoreClass* parseGetClass(const qore_class_private& qc, ClassAccess& n_access) const;

    DLLLOCAL int addBaseClassesToSubclass(QoreClass* sc, bool is_virtual);

    //! how linkBaseClass() adds a parent class to the list of ancestors of a class
    enum class AncestryLinkMode : unsigned char {
        //! the ancestors of the parent class if its hierarchy is valid, then the parent class (addBaseClass())
        Builtin,
        //! the parent class only (QoreClass::addBuiltinBaseClass()); the class is not registered with the parent
        ParentOnly,
        //! the ancestors of the parent class, then the parent class; errors are returned (BCNode::initialize())
        Parse,
    };

    //! adds the ancestors of the parent class \a qc and \a qc itself to the list of ancestors of this class as
    //! \a mode gives and registers this class as a subclass of \a qc if the ancestry of \a qc is not final, so that
    //! the ancestors that \a qc gets later are added to this class (qore#7614)
    /** The class is registered only if its list of ancestors references \a qc afterwards (qore#8504): not if \a qc
        is refused (a circular hierarchy), nor if the list has another class with the ID of \a qc (an import copy
        and the class that it is a copy of have one ID), nor after an exception.

        A builtin base class that is refused (a circular hierarchy) raises a parse error, which makes the module that
        adds it fail to load; the class stays valid without it.  The ancestors of \a qc that were added to the list
        of ancestors before an error or an exception stay in it (each is referenced), until the list is built again
        from the base classes (rebuildAncestors()).

        @param node if not nullptr, the new node of the base class (QoreClass::addBaseClass(), also called by the AOT
        loader for user classes), which the class takes ownership of; it is added to the class's base classes if
        \a qc is added to its list of ancestors or deduplicated by its ID, and freed if not; a node is in the base
        classes of a parsed class already.  If the list does not have \a qc but another class with its ID, the node
        of a builtin class names that class, and the node of a user class references \a qc
        (BCNode::holdUnreferencedClass())
        @return 0 for OK, -1 for error (the Builtin and ParentOnly modes raise their errors as parse errors, and their
        callers ignore the return value)
    */
    DLLLOCAL int linkBaseClass(QoreClass* qc, bool virt, AncestryLinkMode mode, BCNode* node);

    //! returns true if the list of ancestors of this class has \a p itself, not only a class with its ID (qore#8504)
    /** A class is registered as a subclass of a parent class (in the registries of ancestries and of data) only if it
        references the parent class: the registration of a subclass is removed when the subclass is released
        (qore#8487), and until then only its reference keeps the parent class
    */
    DLLLOCAL bool referencesAncestor(const qore_class_private& p) const;

    //! registers a copy of a class whose ancestry was not final when it was copied, and adds the ancestors that the
    //! class got while it was copied (qore#7614)
    /** Called last in the constructor of the copy of an imported class: the list of ancestors of the copy is built
        again from the base classes of the copy, which are those of the source Program, and the copy is registered
        with each of them whose ancestry is not final; if this fails, the registration is undone.

        A copy of the whole namespace whose copies are registered so, or that has the copy of a class whose ancestry
        was not final, is not resolved (qore#7704; see checkResolveCopy()): the copy B' of a class B whose parent
        class A is not complete yet would be repointed to the copy A' of A, which never gets the later base classes
        of A.
    */
    DLLLOCAL void relinkCopiedAncestry(const qore_class_private& old);

    DLLLOCAL void setPublic();

    DLLLOCAL void parseSetBaseClassList(BCList* bcl) {
        assert(!scl);
        if (bcl) {
            scl = bcl;
            if (!has_new_user_changes) {
                has_new_user_changes = true;
            }
            if (!has_sig_changes) {
                has_sig_changes = true;
            }
        }
    }

    DLLLOCAL bool parseHasPendingChanges() const {
        return has_new_user_changes;
    }

    DLLLOCAL bool parseCheckHierarchy(const QoreClass* n_cls, ClassAccess& access) const {
        access = Public;
        return parseCheckHierarchyIntern(n_cls, access, true);
    }

    // the class as a type (parseEqual()): the receiver of the static call of a generic class; not private access
    DLLLOCAL bool parseCheckHierarchyIntern(const QoreClass* n_cls, ClassAccess& access, bool toplevel) const {
        if (parseEqual(*n_cls->priv))
            return true;

        return scl ? scl->parseCheckHierarchy(n_cls, access, toplevel) : false;
    }

    DLLLOCAL VRMutex* getGate() const {
        return &gate;
    }

    // class initialization; inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindAnyMethod(const char* nme, const qore_class_private* class_ctx);

    // class initialization; inaccessible methods are ignored
    DLLLOCAL const QoreMethod* parseFindAnyMethodStaticFirst(const char* nme, const qore_class_private* class_ctx);

    // class initialization
    DLLLOCAL const QoreMethod* parseResolveSelfMethod(const QoreProgramLocation* loc, const char* nme,
            const qore_class_private* class_ctx);
    DLLLOCAL const QoreMethod* parseResolveSelfMethod(const QoreProgramLocation* loc, NamedScope* nme);

    // class initialization
    DLLLOCAL const QoreMethod* parseFindSelfMethod(const char* nme);

    DLLLOCAL char* getHash() const {
        return hash.getHash();
    }

    DLLLOCAL void setSerializer(q_serializer_t m) {
        assert(!serializer);
        serializer = m;
    }

    DLLLOCAL void setDeserializer(q_deserializer_t m) {
        assert(!deserializer);
        deserializer = m;
    }

    // static methods
    //DLLLOCAL static

    DLLLOCAL static char* getHash(const QoreClass& qc) {
        return qc.priv->getHash();
    }

    DLLLOCAL static void parseAddConstant(QoreClass& qc, const QoreProgramLocation* loc, const std::string &cname,
            QoreValue val, ClassAccess access, const QoreTypeInfo* typeInfo = nullptr,
            QoreParseTypeInfo* parseTypeInfo = nullptr) {
        qc.priv->parseAddConstant(loc, cname, val, access, typeInfo, parseTypeInfo);
    }

    DLLLOCAL static LocalVar* getSelfId(const QoreClass& qc) {
        return &qc.priv->selfid;
    }

    DLLLOCAL static QoreObject* execConstructor(const QoreClass& qc, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreListNode* args, ExceptionSink* xsink,
            const QoreTypeInfo* object_type_info = nullptr, bool tmp_args = false) {
        return qc.priv->execConstructor(xsink, rc, variant, args, nullptr, false, object_type_info, tmp_args);
    }

    template <bool Lexical>
    DLLLOCAL static QoreObject* execConstructorWithPolicy(LexicalSemanticPolicy policy, const QoreClass& qc,
            RuntimeConfig& rc, const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
            ExceptionSink* xsink, const QoreTypeInfo* object_type_info = nullptr, bool tmp_args = false) {
        if constexpr (Lexical) {
            return qc.priv->execConstructor(policy, xsink, rc, variant, args, nullptr, false, object_type_info,
                tmp_args);
        } else {
            return execConstructor(qc, rc, variant, args, xsink, object_type_info, tmp_args);
        }
    }

    DLLLOCAL static bool injected(const QoreClass& qc) {
        return qc.priv->inject;
    }

    DLLLOCAL static QoreClass* makeImportClass(const QoreClass& qc, QoreProgram* spgm, const char* nme, bool inject,
            const qore_class_private* injectedClass, qore_ns_private* ns, q_setpub_t set_pub) {
        qore_class_private* priv = new qore_class_private(*qc.priv, ns, spgm, nme, inject, injectedClass, set_pub);
        //printd(5, "qore_program_private::makeImportClass() name: '%s' as '%s' inject: %d rv: %p\n", qc.getName(),
        //    priv->name.c_str(), inject, priv->cls);
        return priv->cls;
    }

    DLLLOCAL static const QoreMethod* runtimeFindCommittedStaticMethod(const QoreClass& qc, const char* nme,
            ClassAccess& access, const qore_class_private* class_ctx) {
        return qc.priv->runtimeFindCommittedStaticMethod(nme, access, class_ctx);
    }

    DLLLOCAL static const QoreMethod* parseFindLocalMethod(const QoreClass& qc, const char* mname) {
        return qc.priv->parseFindLocalMethod(mname);
    }

    DLLLOCAL static bool parseHasPendingChanges(const QoreClass& qc) {
        return qc.priv->parseHasPendingChanges();
    }

    DLLLOCAL static int parseCheckMemberAccess(const QoreClass& qc, const QoreProgramLocation* loc, const char* mem,
            const QoreTypeInfo*& memberTypeInfo, int pflag) {
        return qc.priv->parseCheckMemberAccess(loc, mem, memberTypeInfo, pflag);
    }

    DLLLOCAL static bool runtimeHasCallableMethod(const QoreClass& qc, const char* m) {
        return qc.priv->runtimeHasCallableMethod(m, QCCM_NORMAL | QCCM_STATIC);
    }

    DLLLOCAL static bool runtimeHasCallableNormalMethod(const QoreClass& qc, const char* m) {
        return qc.priv->runtimeHasCallableMethod(m, QCCM_NORMAL);
    }

    DLLLOCAL static bool runtimeHasCallableStaticMethod(const QoreClass& qc, const char* m) {
        return qc.priv->runtimeHasCallableMethod(m, QCCM_STATIC);
    }

    DLLLOCAL static int runtimeCheckInstantiateClass(const QoreClass& qc, ExceptionSink* xsink) {
        return qc.priv->runtimeCheckInstantiateClass(xsink);
    }

    //! Checks that a class resolved by name when an object is constructed may be instantiated
    /** A class named in source code is checked against the Program's sandboxing restrictions and for abstract
        methods when the construction is parsed.  A class that is only resolved by name when the object is
        constructed - an AOT build-group class deferred at parse time, or a class named by a string - misses both
        parse-time checks, so every construction that resolves its class by name must make them here instead, in
        every execution mode.

        @param qc the class resolved by name
        @param pgm the Program whose sandboxing restrictions apply; if nullptr, only the abstract-class check is
        made
        @param xsink raises \c CREATE-OBJECT-ERROR if the Program's parse options exclude the class's functional
        domain, or \c ABSTRACT-CLASS-ERROR if the class still has abstract methods

        @return 0 if the class may be instantiated, -1 if an exception was raised
    */
    DLLLOCAL static int runtimeCheckInstantiateClassByName(const QoreClass& qc, const QoreProgram* pgm,
            ExceptionSink* xsink);

    DLLLOCAL static int parseInitPartial(QoreClass& qc) {
        return qc.priv->parseInitPartial();
    }

    DLLLOCAL static void parseCommit(QoreClass& qc) {
        qc.priv->parseCommit();
    }

    //! Returns true if the commit of a parse has to initialize the constants and static variables of the class
    /** Not those of a class of code that is not committed yet, which the initializer of a constant has parsed: the
        commit of that code initializes them
    */
    DLLLOCAL static bool needsParseCommitRuntimeInit(const QoreClass& qc) {
        return !qc.priv->parseCommitRuntimeInitDone && qc.priv->initialized;
    }

    DLLLOCAL static void parseCommitRuntimeInit(QoreClass& qc, ExceptionSink* xsink) {
        qc.priv->parseCommitRuntimeInit(xsink);
    }

    DLLLOCAL static void parseRollback(QoreClass& qc, ExceptionSink* xsink) {
        qc.priv->parseRollback(xsink);
    }

    DLLLOCAL static void resolveCopy(QoreClass& qc) {
        qc.priv->resolveCopy();
    }

    DLLLOCAL static int addUserMethod(QoreClass& qc, const char* mname, MethodVariantBase* f, bool n_static,
            int64_t decl_seq = -1) {
        return qc.priv->addUserMethod(mname, f, n_static, decl_seq);
    }

    DLLLOCAL static void initialize(QoreClass& qc) {
        qc.priv->initialize();
    }

    DLLLOCAL static void parseSetBaseClassList(QoreClass& qc, BCList* bcl) {
        qc.priv->parseSetBaseClassList(bcl);
    }

    DLLLOCAL static BCList* getBaseClassList(const QoreClass& qc) {
        return qc.priv->scl;
    }

    DLLLOCAL static void parseAddStaticVar(QoreClass* qc, char* dname, ClassAccess access, QoreVarInfo* VarInfo) {
        qc->priv->parseAddStaticVar(dname, access, VarInfo);
    }

    // searches only the current class, returns 0 if private found and not accessible in the current parse context
    DLLLOCAL static QoreValue parseFindLocalConstantValue(QoreClass* qc, const char* cname,
            const QoreTypeInfo*& typeInfo, bool& found,
            const QoreProgramLocation* consumer_loc = nullptr) {
        return qc->priv->parseFindLocalConstantValue(cname, typeInfo, found, consumer_loc);
    }

    // searches only the current class, returns 0 if private found and not accessible in the current parse context
    DLLLOCAL static QoreVarInfo* parseFindLocalStaticVar(const QoreClass* qc, const char* vname) {
        return qc->priv->parseFindLocalStaticVar(vname);
    }

    // searches this class and all superclasses
    DLLLOCAL static QoreValue parseFindConstantValue(QoreClass* qc, const char* cname, const QoreTypeInfo*& typeInfo,
            bool& found, const qore_class_private* class_ctx,
            const QoreProgramLocation* consumer_loc = nullptr) {
        return qc->priv->parseFindConstantValue(cname, typeInfo, found, class_ctx, consumer_loc);
    }

    // searches this class and all superclasses, if check = false, then assumes parsing from within the class
    // (parse_get_class() == this class)
    DLLLOCAL static QoreVarInfo* parseFindStaticVar(const QoreClass* qc, const char* vname, const QoreClass*& nqc,
            ClassAccess& access, bool check = false) {
        return qc->priv->parseFindStaticVar(vname, nqc, access, check);
    }

    DLLLOCAL static int parseCheckInternalMemberAccess(const QoreClass* qc, const char* mem,
            const QoreTypeInfo*& memberTypeInfo, const QoreProgramLocation* loc, int pflag = 0) {
        return qc->priv->parseCheckInternalMemberAccess(mem, memberTypeInfo, loc, pflag);
    }

    DLLLOCAL static int parseResolveInternalMemberAccess(const QoreClass* qc, const char* mem,
            const QoreTypeInfo*& memberTypeInfo) {
        return qc->priv->parseResolveInternalMemberAccess(mem, memberTypeInfo);
    }

    DLLLOCAL static const QoreMethod* parseFindSelfMethod(QoreClass* qc, const char* mname) {
        return qc->priv->parseFindSelfMethod(mname);
    }

    DLLLOCAL static void parseAddMember(QoreClass& qc, char* nme, ClassAccess access, QoreMemberInfo* mInfo) {
        qc.priv->parseAddMember(nme, access, mInfo);
    }

    DLLLOCAL static QoreValue evalPseudoMethod(const QoreClass* qc, const QoreValue n, const char* name,
            const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
        return qc->priv->evalPseudoMethod(n, name, args, rc, xsink);
    }

    DLLLOCAL static QoreValue evalPseudoMethod(const QoreClass* qc, const QoreMethod* m,
            const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args,
            RuntimeConfig& rc, ExceptionSink* xsink) {
        return qc->priv->evalPseudoMethod(m, variant, n, args, rc, xsink);
    }

    DLLLOCAL static bool parseCheckPrivateClassAccess(const QoreClass& qc,
            const qore_class_private* oqc = parse_get_class_priv()) {
        return qc.priv->parseCheckPrivateClassAccess(oqc);
    }

    //! Returns true if \a oqc is \a qc or an accessible subclass of \a qc (qore#9344)
    DLLLOCAL static bool parseCheckSelfClassAccess(const QoreClass& qc,
            const qore_class_private* oqc = parse_get_class_priv()) {
        return qc.priv->parseCheckSelfClassAccess(oqc);
    }

    DLLLOCAL static bool runtimeCheckPrivateClassAccess(const QoreClass& qc,
            const qore_class_private* oqc = runtime_get_class()) {
        return qc.priv->runtimeCheckPrivateClassAccess(oqc);
    }

    //! Returns true if \a oqc is \a qc or an accessible subclass of \a qc at runtime (qore#9344)
    DLLLOCAL static bool runtimeCheckSelfClassAccess(const QoreClass& qc,
            const qore_class_private* oqc = runtime_get_class()) {
        return qc.priv->runtimeCheckSelfClassAccess(oqc);
    }

    //! Returns true if \a oqc is \a qc or derives from \a qc through any inheritance edge (qore#9344)
    DLLLOCAL static bool runtimeCheckSelfClassMembership(const QoreClass& qc,
            const qore_class_private* oqc = runtime_get_class()) {
        return qc.priv->runtimeCheckSelfClassMembership(oqc);
    }

    //! Returns true if code running in a class context can call a variant of a method found by name at run time
    /** As the variant search of a method call (CodeEvaluationHelper::findVariant()) allows it: a private variant
        only with a class context that may access the private members of the method's class (not one only related to
        the class of the object), a private:internal variant only from its own class (qore#6735)

        @param m the method found
        @param v a variant of the method (of the method's own class)
        @param class_ctx the class context of the call, checked against the object's class; nullptr if none
    */
    DLLLOCAL static bool runtimeCheckMethodVariantAccess(const QoreMethod& m, const AbstractQoreFunctionVariant* v,
            const qore_class_private* class_ctx);

    //! returns the class context of an access of the member \a mem of an object of the class \a qc when the class
    //! context has no private access to \a qc, as runtimeCheckPrivateClassAccess() checks (issue #6800)
    /** The class context if it has the storage of the member in the objects of \a qc: the class that declares a member
        and the classes between it and a class that inherits it with \c private:internal use the member on the objects
        of the subclasses of that class, through any reference, as through \c self; otherwise nullptr
    */
    DLLLOCAL static const qore_class_private* runtimeGetMemberStorageContext(const QoreClass& qc, const char* mem,
            const qore_class_private* class_ctx) {
        return qc.priv->runtimeHasMemberStorageContext(mem, class_ctx) ? class_ctx : nullptr;
    }

    //! returns true if the member \a mem of this class has a storage of its own for the class context \a class_ctx:
    //! \a class_ctx is on the path of a private:internal inheritance to the member (issue #6800)
    DLLLOCAL QORE_INTERN_NOINLINE bool runtimeHasMemberStorageContext(const char* mem,
            const qore_class_private* class_ctx) const;

    DLLLOCAL static qore_type_result_e parseCheckCompatibleClass(const QoreClass* qc, const QoreClass* oc) {
        if (!oc)
            return QTI_NOT_EQUAL;
        return qc->priv->parseCheckCompatibleClass(*(oc->priv));
    }

    DLLLOCAL static qore_type_result_e runtimeCheckCompatibleClass(const QoreClass& qc, const QoreClass& oc) {
        return qc.priv->runtimeCheckCompatibleClass(*oc.priv);
    }

    DLLLOCAL static qore_class_private* get(QoreClass& qc) {
        return qc.priv;
    }

    DLLLOCAL static const qore_class_private* get(const QoreClass& qc) {
        return qc.priv;
    }

    //! Marks a builtin class that belongs to no binary module (qore#7533)
    /** A class of the static system namespace (Qore::), marked when the namespace has been built, a pseudo-class or
        a tombstone class, marked when it is created, before it is shared with another thread; see isTypeOwnerModule()
    */
    DLLLOCAL static void setNotModuleDecl(QoreClass& qc) {
        qc.priv->not_module_decl = true;
        // the uncontrolled APIs of the library (the trust APIs of SandboxManager) run no foreign code (qore#7832)
        qc.priv->enforced_dom = QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
    }

    //! returns the restriction classes that code restricted from them is refused the class for, in addition to its
    //! functional domain (qore#7832)
    /** 0 if the class does not have the uncontrolled-API domain; else the classes of
        QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that the runtime of the class does not enforce, if it was created with
        the domain, with those of its parent classes that have the domain; a class that has the domain from none of
        them is refused all classes that it does not enforce (fail closed).  Not a hot path: called only for a class of
        the domain, where PO_NO_UNCONTROLLED_APIS is checked
    */
    DLLLOCAL int64 getUncontrolledApiImpliedDomain() const;

    //! returns the restriction classes that code restricted from them is refused a builtin method variant of the
    //! uncontrolled-API domain of this class for (qore#7832)
    DLLLOCAL int64 getUncontrolledApiMethodImpliedDomain() const {
        return QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced_dom;
    }

    //! marks a builtin method variant that the code of another module than the class's adds to the class: it is
    //! judged by its own stamp, at most the class's (qore#7832)
    DLLLOCAL void stampForeignBuiltinMethod(MethodVariantBase* variant) const;

    DLLLOCAL static bool isPublic(const QoreClass& qc) {
        return qc.priv->pub;
    }

    DLLLOCAL static bool isUserPublic(const QoreClass& qc) {
        return qc.priv->pub && !qc.priv->sys;
    }

    DLLLOCAL static bool isReexport(const QoreClass& qc) {
        return qc.priv->reexport;
    }

    DLLLOCAL static void setReexport(QoreClass& qc, bool v = true) {
        qc.priv->reexport = v;
    }

    DLLLOCAL static bool isFinal(const QoreClass& qc) {
        return qc.priv->final;
    }

    DLLLOCAL static void setPublic(QoreClass& qc) {
        qc.priv->setPublic();
    }

    DLLLOCAL static bool isDeprecated(const QoreClass& qc) {
        return qc.priv->deprecated;
    }

    DLLLOCAL static void setDeprecated(QoreClass& qc) {
        qc.priv->deprecated = true;
    }

    //! raises a \c deprecated parse warning for a reference to the class at \a loc if it is deprecated (qore#95)
    /** No warning is raised for a reference in the class itself, or in another deprecated class

        @param loc the location of the reference
        @param ctx the class whose code has the reference, if any
    */
    DLLLOCAL void parseCheckDeprecated(const QoreProgramLocation* loc, const qore_class_private* ctx) const;

    //! raises a \c deprecated parse warning for a reference to the class at \a loc in the code being parsed
    DLLLOCAL void parseCheckDeprecated(const QoreProgramLocation* loc) const;

    DLLLOCAL static void setFinal(QoreClass& qc) {
        assert(!qc.priv->final);
        qc.priv->final = true;
        //printd(5, "class '%s' set to final\n", qc.getName());
    }

    //! Returns a number that identifies this allocation of the class data: no other class data, before or after, has it
    /** A copy of a class (in another Program) has the class ID of the original, and the address of class data that has
        been freed can be given to another class; this number is unique for each qore_class_private (QoreClass objects
        that share the private data share it), so a cache keyed on it cannot take another class for one that it has
        seen (see ParseObjectMethodReferenceNode::makeReference())
    */
    DLLLOCAL static uint64_t getAllocationId(const QoreClass& qc) {
        return qc.priv->allocation_id;
    }

protected:
        DLLLOCAL ~qore_class_private();

    //! Releases the methods, the static variables and their values and the source Program
    /** Called by the destructor, and when the class is retired (\a retiring); can be called again
    */
    DLLLOCAL void releaseMethodsAndData(bool retiring);

    // QoreTypeOwner (issue #5790)
    DLLLOCAL const void* getTypeOwnerKey() const {
        return cls;
    }

    DLLLOCAL const QoreTypeInfo* getTypeOwnerType() const {
        // a class that does not own its types does not keep them
        return owns_typeinfo ? typeInfo : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeOwnerOrNothingType() const {
        return owns_ornothingtypeinfo ? orNothingTypeInfo : nullptr;
    }

    DLLLOCAL int getTypeOwnerReferenceCount() const {
        return refs.reference_count();
    }

    DLLLOCAL bool isTypeOwnerSystem() const {
        return sys && !program_local.load(std::memory_order_acquire);
    }

    //! A builtin class that is not one of the static system namespace (Qore::), a pseudo-class or a tombstone: a
    //! binary module's (qore#7533)
    /** Decided by ownership, not by the module context of its creation: a binary module can create builtin classes
        after its initialization (module-jni and module-python create them when they are first needed, with no module
        context or with that of a user module being parsed); a class shares its private data with its copies in
        Programs, and an imported copy keeps the flag of its source; a class that a binary module added to a Program at
        run time, and the imported copy of a builtin class, are the Program's (program_local, qore#7540)
    */
    DLLLOCAL bool isTypeOwnerModule() const {
        // a class that a binary module added to a Program at run time is the Program's (qore#7540)
        return isTypeOwnerSystem() && !not_module_decl;
    }

public:
    //! Makes the import copy of a class reference its source if the source is a builtin class that a binary module
    //! added to another Program (or the import copy of a builtin class there), unless it references it already
    //! (import_source; qore#7680)
    /** The copy shares the types of its source (of its methods' signatures, members and base classes), which is freed
        with its Program otherwise; a source of a user class is referenced when it has a source Program that is not the
        importing one (see the copy constructor).  Called before the copy is published; \a other_program is true if
        the source does not belong to the importing Program
    */
    DLLLOCAL void refMortalImportSource(const qore_class_private& src, bool other_program) {
        if (import_source || !other_program || !src.sys || src.type_owner.isTypeOwnerSystem()) {
            return;
        }
        src.ref();
        import_source = const_cast<qore_class_private*>(&src);
    }

    //! Marks a builtin class as owned by the Program to whose namespace it is added; returns true if it was marked now
    //! and adds its types to \a marked_types (qore#7540)
    /** A class made with a type of its module (QoreClass(..., const QoreTypeInfo*)) is not marked and stays immortal:
        the types derived from that type cannot be orphaned when the class is freed (getTypeOwnerType() is nullptr)
    */
    DLLLOCAL bool setProgramLocal(type_vec_t& marked_types, std::vector<QoreTypeOwner*>& marked_owners) {
        if (!sys || !owns_typeinfo || program_local.load(std::memory_order_relaxed)) {
            return false;
        }
        marked_types.push_back(getTypeInfo());
        marked_types.push_back(getOrNothingTypeInfo());
        marked_owners.push_back(&type_owner);
        program_local.store(true, std::memory_order_release);
        return true;
    }

protected:

    DLLLOCAL bool keepsTypeOwnerMembers() const {
        return false;
    }

    //! A retired class keeps only what the type checks of its types read
    /** Its name, ID, signature hash, type parameters, types and base class list (with the classes it holds); its
        methods, members, constants and static variables are released
    */
    DLLLOCAL void retireTypeOwner();

    DLLLOCAL void freeTypeOwner();

    //! The declarations named by the types of the members, static variables and method signatures
    DLLLOCAL void getTypeOwnerNames(std::vector<QoreTypeOwner*>& names) const;

    //! The binary module declarations named by the types of the members, static variables, method signatures and
    //! type parameters of a binary module's class and of its module base classes (qore#7533)
    DLLLOCAL void getTypeOwnerModuleSignatureNames(std::vector<QoreTypeOwner*>& names) const;

    //! Calls \a f with each type of the members, static variables, method signatures and type parameters, with the
    //! default types and bounds of the type parameters of the methods; \a f can be called with nullptr
    template <typename F>
    DLLLOCAL void forEachTypeOwnerType(F&& f) const;


    //! The base classes (the special method list of the class holds a reference to each) and the source of an imported
    //! class
    DLLLOCAL void getTypeOwnerHeldRefs(std::vector<QoreTypeOwner*>& refs) const {
        if (scl) {
            for (auto& i : scl->sml.view()) {
                refs.push_back(&i.first->priv->type_owner);
            }
        }
        if (import_source) {
            refs.push_back(&import_source->type_owner);
        }
        // the class that this class is injected in place of, so that the scan of the survivors that only each other
        // keep counts the reference (qore#7664)
        if (injectedClass) {
            refs.push_back(&const_cast<qore_class_private*>(injectedClass)->type_owner);
        }
    }

    DLLLOCAL void refTypeOwner() {
        ref();
    }

    //! A class has no cache of declarations (see QoreTypeOwner::getTypeOwnerCachedDecls())
    DLLLOCAL void getTypeOwnerCachedDecls(std::vector<QoreTypeOwner*>& owners) const {
    }

    DLLLOCAL void derefTypeOwner() {
        deref(false, false, false);
    }

public:
    //! the declaration's QoreTypeOwner (issue #5790); the last member, so the layout of the others is not changed
    QoreTypeOwnerOf<qore_class_private> type_owner{this};
private:
    //! the unique number of this allocation of the class (see getAllocationId()); the last member, so that adding it
    //! does not move the others
    const uint64_t allocation_id = qore_class_next_allocation_id();


    //! the states of ns_owner_state
    enum : unsigned char {
        //! not looked up yet, or looked up again (the namespace or its owner has changed)
        NSO_UNKNOWN = 0,
        //! no Program owns the namespace (a builtin class only)
        NSO_UNOWNED = 1,
        //! the Program ns_pgm, with the ID ns_pgm_id, owns the namespace
        NSO_PROGRAM = 2,
    };

    //! the state of the Program that owns the namespace of the class (decl_ns), cached for the readers that do not
    //! dereference the namespace (see getNamespaceOwner(), qore#8155)
    /** Written under dataLock(), after ns_pgm and ns_pgm_id, and reset there when the namespace or its owner changes;
        after the other members, so that adding them does not move the others
    */
    mutable std::atomic<unsigned char> ns_owner_state{NSO_UNKNOWN};
    //! the Program that owns the namespace of the class, if cached (ns_owner_state is NSO_PROGRAM); stored last when it
    //! is cached and cleared first when the cache is reset, so that a reader tests it alone; not referenced
    mutable std::atomic<QoreProgram*> ns_pgm{nullptr};
    //! the ID of ns_pgm, which tells it from a later Program at the same address
    mutable std::atomic<qore_program_id_t> ns_pgm_id{0};
    //! true once ns_pgm is found to have module lifetime (see QoreDeclaringProgramHelper::enter()); never cleared
    mutable std::atomic<bool> ns_pgm_module_lifetime{false};
    //! the Program that the class holds a dependency reference to, the first that owned its namespace when it was
    //! looked up (lookupNamespaceOwnerLocked()); released when the class is destroyed
    /** It keeps the Program allocated while the class exists, so that the cached owner (ns_pgm), which is only cached if
        it is this Program, can be used without a reference or a lock: a Program whose namespaces are destroyed stays
        allocated, and entering it fails then.  Written once, under dataLock(), before the state is cached
    */
    mutable std::atomic<QoreProgram*> ns_pgm_dep{nullptr};

    //! sets the namespace; called with dataLock() held
    DLLLOCAL void setNamespaceIntern(qore_ns_private* n) {
        resetNamespaceOwnerIntern();
        if (n) {
            recordNamespaceInfoIntern(n);
        }
        decl_ns.store(n, std::memory_order_release);
    }

    //! Records decl_ns_path and decl_ns_visible from \a n; called with dataLock() held (qore#8784)
    DLLLOCAL void recordNamespaceInfoIntern(const qore_ns_private* n);

    //! Refreshes decl_ns_visible (no allocation) when \a n is being destroyed; called with dataLock() held (qore#8784)
    DLLLOCAL void updateNamespaceVisibilityOnDeleteIntern(const qore_ns_private* n) noexcept;

    //! makes the readers look up the Program that owns the namespace again; called with dataLock() held
    DLLLOCAL void resetNamespaceOwnerIntern() const {
        ns_pgm.store(nullptr, std::memory_order_release);
        ns_owner_state.store(NSO_UNKNOWN, std::memory_order_release);
        ns_pgm_module_lifetime.store(false, std::memory_order_relaxed);
    }

    //! Returns true if \a p is the Program that the class holds a dependency reference to (see ns_pgm_dep)
    DLLLOCAL bool holdsNamespaceProgram(const QoreProgram* p) const {
        return p == ns_pgm_dep.load(std::memory_order_acquire);
    }

    //! returns the namespace of the class in \a n and the Program that owns it, referenced, if a Program owns it
    /** @param owned set to true if a Program owns the namespace
        @return the Program, referenced, or nullptr if no Program owns the namespace, or if it has no reference left
        (it is being deleted)
    */
    DLLLOCAL QoreProgram* refNamespaceOwner(qore_ns_private*& n, bool& owned) const;

    //! looks up the Program that owns the namespace of the class under dataLock() and caches it; see
    //! getNamespaceOwner()
    DLLLOCAL QORE_INTERN_NOINLINE bool getNamespaceOwnerSlow(QoreProgram*& p, qore_program_id_t& id) const;

    //! returns the namespace of the class in \a n and true with the Program that owns it and its ID, if a Program owns
    //! it; called with dataLock() held, it caches the Program
    DLLLOCAL bool lookupNamespaceOwnerLocked(qore_ns_private*& n, QoreProgram*& p, qore_program_id_t& id) const;

    //! the part of enterNamespace() for a namespace that a Program owns that the caller is not in: takes a
    //! reference to the runtime namespace lock of its root namespace and the read lock in \a h
    DLLLOCAL QORE_INTERN_NOINLINE qore_ns_private* enterNamespaceSlow(QoreNamespaceEntry& h) const;

    friend class QoreSourceProgramHolder;

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_CLASS);
};

//! The tag of the constructor of QoreSourceProgramHolder that always inlines the lookup of the source Program
struct QoreSourceProgramInlineTag {
};

//! Holds the Program that user code runs in while the calling thread runs it: the source Program of a class or the
//! Program that defined a function
/** User code belongs to the Program that defines it, and runs in that Program when another Program calls it: the
    methods of a class in the source Program of the class (set()), and a function in the Program that defined it
    (setVariant()), so that a function and a method of a module behave alike at the Program barrier.  That Program can
    be deleted in another thread while a Program sharing the code calls it: the holder keeps it allocated, and
    entering it (ProgramThreadCountContextHelper) fails once its teardown has started.  A call within the Program, the
    usual case, takes no reference and no lock.  Declared before the ProgramThreadCountContextHelper (or the
    CodeEvaluationHelper) that enters the Program, so that the Program is released after the thread has left it.
*/
class QoreSourceProgramHolder {
public:
    //! creates the holder; set() takes the Program
    DLLLOCAL QoreSourceProgramHolder(ExceptionSink* xsink) : xsink(xsink) {
    }

    //! takes the source Program of the class; see qore_class_private::getSourceProgramForCall()
    DLLLOCAL QoreSourceProgramHolder(const qore_class_private* c, ExceptionSink* xsink) : xsink(xsink) {
        set(c);
    }

    //! takes the source Program of the class with the lookup always inlined (see setInline())
    /** For the method calls of the interpreter (executeInterpreterInlineIRMethodTarget() and
        tryExecuteInterpreterInlineIRStaticMethod()), where an out-of-line call of set() costs every call; the other
        callers use the constructor above, so that their code (qore_get_method_pgm_context(), for one) is not grown
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreSourceProgramHolder(const qore_class_private* c, ExceptionSink* xsink,
            QoreSourceProgramInlineTag) : xsink(xsink) {
        setInline(c);
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreSourceProgramHolder() {
        // a call within the Program, or into a module's Program, takes no reference
        if (referenced) {
            release();
        }
    }

    QoreSourceProgramHolder(const QoreSourceProgramHolder&) = delete;
    QoreSourceProgramHolder& operator=(const QoreSourceProgramHolder&) = delete;

    //! takes the source Program of the class; may be called once
    DLLLOCAL void set(const qore_class_private* c) {
        setInline(c);
    }

    //! takes the source Program of the class as set() does, inlined explicitly; may be called once
    /** For the inline calls of methods in the IR interpreter (executeInterpreterInlineIRMethodTarget(),
        tryExecuteInterpreterInlineIRStaticMethod()), which are on the path of a recursion of interpreted code: called
        out of line there, set() puts the holder in their frames (16 bytes each; GCC stopped inlining it when the unit
        grew, qore#8170, see tools/hot-inlining.txt), while set() stays as GCC compiles it for its other callers
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void setInline(const qore_class_private* c) {
        assert(!pgm);
        pgm = c ? c->getSourceProgramForCall(referenced, &deleted) : nullptr;
    }

    //! takes the Program that defined a user variant (the code of a function); may be called once
    /** The Program is identified by its address and ID (UserVariantBase::pgm and UserVariantBase::pgm_id), as it can
        have been deleted: a reference is taken only if it is still registered, and \a sourceDeleted() is true if it
        is not.  No reference is taken if the Program is \a cur_pgm, the thread's current Program, or \a call_pgm, the
        explicit Program of the call, which the caller keeps allocated for the call (QoreProgram::callFunction()), or
        if it has module lifetime
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void setVariant(const UserVariantBase* uvb, const QoreProgram* cur_pgm,
            const QoreProgram* call_pgm = nullptr) {
        assert(!pgm);
        assert(uvb);
        QoreProgram* p = uvb->pgm;
        if (!p) {
            return;
        }
        // the ID tells the variant's Program from a later one at the same address
        if ((p == cur_pgm || p == call_pgm) && p->getProgramId() == uvb->pgm_id) {
            pgm = p;
            return;
        }
        // a module's Program stays allocated while any code can run (module lifetime), so a call from another Program
        // needs no reference to it; entering it fails once its teardown has started
        if (uvb->pgm_module_lifetime.load(std::memory_order_acquire) && qore_module_lifetime_active()) {
            pgm = p;
            return;
        }
        setVariantSlow(uvb);
    }

    //! takes the Program that defined a user variant, called from the thread's current Program; see setVariant()
    DLLLOCAL void setVariant(const UserVariantBase* uvb) {
        setVariant(uvb, ::getProgram());
    }

    //! takes the Program that owns the namespace of the class, if a Program owns it, for a class that has no source
    //! Program; may be called once, when set() found no Program (qore#8155)
    /** The namespace is not dereferenced (qore_class_private::getNamespaceOwner()), and the Program is identified by
        its address and ID, as it can be deleted in another thread: a reference is taken unless it is the thread's
        current Program, which is read only then, or has module lifetime.

        @return false if the Program that owns the namespace has been deleted, or its last reference released, in
        which case get() returns nullptr; true otherwise, with get() returning nullptr if the class has no namespace or
        one that no Program owns
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool setNamespaceProgram(const qore_class_private* c) {
        assert(!pgm);
        QoreProgram* p;
        qore_program_id_t id;
        if (!c->getNamespaceOwner(p, id)) {
            return true;
        }
        // the Program that the class holds a dependency reference to stays allocated while the class exists (entering
        // it fails once its teardown has started): no reference is needed; it is the cached owner
        if (c->holdsNamespaceProgram(p)) {
            pgm = p;
            return true;
        }
        // the ID tells the Program from a later one at the same address
        if (p == ::getProgram() && p->getProgramId() == id) {
            pgm = p;
            return true;
        }
        return setNamespaceProgramSlow(c, p, id);
    }

    //! takes the Program with the ID \a id, which has released a class that it compiled; may be called once, when set()
    //! found no Program
    /** sourceDeleted() returns true afterwards if the Program does not exist any more, or if a reference to it is
        needed and there is no exception sink to release it with
    */
    DLLLOCAL QORE_INTERN_NOINLINE void setReleasedProgram(qore_program_id_t id);

    //! the Program, or nullptr if the class has no source Program (it has released the class, or it is deleted)
    DLLLOCAL QoreProgram* get() const {
        return pgm;
    }

    //! true if the class has a source Program that is being deleted, so its code cannot run
    DLLLOCAL bool sourceDeleted() const {
        return deleted;
    }

    //! the exception sink given
    DLLLOCAL ExceptionSink* getExceptionSink() const {
        return xsink;
    }

    //! releases any held reference and resets the holder so it may be reused
    DLLLOCAL void reset() {
        if (referenced) {
            release();
            referenced = false;
        }
        pgm = nullptr;
        deleted = false;
    }

private:
    QoreProgram* pgm = nullptr;
    ExceptionSink* xsink;
    bool referenced = false;
    bool deleted = false;

    //! takes the Program of a variant that is neither current nor held by the caller nor has module lifetime
    DLLLOCAL QORE_INTERN_NOINLINE void setVariantSlow(const UserVariantBase* uvb);

    //! takes the Program \a p with the ID \a id that owns the namespace of the class, which is not current; see
    //! setNamespaceProgram()
    DLLLOCAL QORE_INTERN_NOINLINE bool setNamespaceProgramSlow(const qore_class_private* c, QoreProgram* p,
            qore_program_id_t id);

    //! releases the reference taken to the Program
    DLLLOCAL QORE_INTERN_NOINLINE void release();
};

//! Pairs QoreSourceProgramHolder and QoreProgramLookupEntry in the required destruction order
//! (leave the Program before releasing the source Program reference) for dynamic method dispatch (qore#8207)
struct QoreMethodDispatchEntry {
    QoreSourceProgramHolder source_pgm_holder;
    QoreProgramLookupEntry pgm_entry;

    DLLLOCAL QoreMethodDispatchEntry(ExceptionSink* xsink)
        : source_pgm_holder(xsink), pgm_entry(xsink) {
    }

    QoreMethodDispatchEntry(const QoreMethodDispatchEntry&) = delete;
    QoreMethodDispatchEntry& operator=(const QoreMethodDispatchEntry&) = delete;

    DLLLOCAL void release() {
        pgm_entry.release();
        source_pgm_holder.reset();
    }
};

//! Releases a QoreMethodDispatchEntry when it goes out of scope, if set()
/** Declared before a lock that the code holds while it looks up a method, so that the entry, and with it a reference
    to the source Program that can be the last one, is released after the lock is released
*/
class QoreMethodDispatchEntryReleaser {
public:
    DLLLOCAL QoreMethodDispatchEntryReleaser() = default;

    DLLLOCAL ~QoreMethodDispatchEntryReleaser() {
        if (entry) {
            entry->release();
        }
    }

    QoreMethodDispatchEntryReleaser(const QoreMethodDispatchEntryReleaser&) = delete;
    QoreMethodDispatchEntryReleaser& operator=(const QoreMethodDispatchEntryReleaser&) = delete;

    //! releases \a e when this object goes out of scope
    DLLLOCAL void set(QoreMethodDispatchEntry& e) {
        entry = &e;
    }

private:
    QoreMethodDispatchEntry* entry = nullptr;
};

//! Returns the Program that a method of the class runs in; \a holder keeps the source Program for the call
/** Returns nullptr if the method runs in the caller's Program; the holder must be declared before the helper that
    enters the Program returned
*/
//! Returns true if objects are created and destroyed without the shortcuts of qore#7336
/** Set with the environment variable \c QORE_DISABLE_DIRECT_OBJECT_CALLS (testing only; read once when the library is
    loaded); it only turns optimizations off, which do what the general path does, so that the tests can compare
    what the shortcuts do with what the general call path does: the creation of the members of a class without
    member initializers (qore_class_private::initMembers()), the calls of builtin constructors without arguments and of
    builtin destructors without a CodeEvaluationHelper, and the direct calls of user constructors; see
    design/object-construction-cost.md
*/
DLLLOCAL bool qore_direct_object_calls_disabled();

DLLLOCAL QoreProgram* qore_get_method_pgm_context(const QoreClass& cls, QoreSourceProgramHolder& holder,
        QoreProgram* explicit_pgm = nullptr);

//! Returns true if a method call of the class decides the Program that it runs in itself
/** Its source Program or the Program of its namespace, which a call from code of another Program enters (see
    qore_get_method_pgm_context()); for a class that its source Program has released, that Program, if it still runs
    code, for a user class (otherwise the call is refused), and the Program of the calling code for a builtin class; for
    a class whose owning Program has been deleted, none (the call is refused)
*/
DLLLOCAL bool qore_method_call_has_pgm_context(const QoreClass& cls);

//! Refuses a call of a method, whose variant is selected for the arguments, of a class whose owning Program has been
//! deleted if any of its variants has a functional domain (see qore_class_check_deleted_owner())
/** @return 0 if the call is not refused, -1 if it is (\c PROGRAM-ERROR raised)
*/
DLLLOCAL int qore_check_method_deleted_owner(const QoreMethod& m, ExceptionSink* xsink);

//! Returns the runtime parse options that a call from the code of \a caller_pgm runs with once it entered \a pgm
/** As CodeEvaluationHelper::initImpl() sets them: the options of \a pgm with the runtime override of the thread
    applied; when \a pgm is not a module's and the calling code runs in another Program, module code does not take the
    options of its own Program for the call (see runtime_suspend_module_own_access_override())
*/
DLLLOCAL QoreParseOptions qore_get_entered_call_parse_options(const QoreProgram* pgm, const QoreProgram* caller_pgm);

//! Checks a method variant that a call through the C++ API fixes before the call (qore#8086)
/** The variant is decided as the run-time variant search of a direct call of the method from the calling code
    decides it (see QoreFunction::runtimeFindVariant()): against the options of the Program that the method call
    enters (qore_get_method_pgm_context()) and, for a builtin method, against those of the calling code if that is
    another Program; for a class whose method call enters no other Program, against the options of the calling code.

    @param func the method
    @param cls the class of the method
    @param variant the variant, which belongs to \a func; not nullptr: a call without a variant selects it for the
    arguments (qore#8227)
    @param xsink for the exception

    @return 0 if the call is allowed, -1 if not (\c INVALID-FUNCTION-ACCESS or \c PROGRAM-ERROR raised)
*/
DLLLOCAL int qore_check_external_fixed_method_variant(const QoreFunction* func, const QoreClass& cls,
        const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink);

//! Makes an object of \a cls as the running code's own new would, with the constructor selected for \a args
/** As QoreClass::execConstructor(), without the check of an object made by C++ code in a lent Program call
    (qore_lent_call_check_object_by_name(), qore#8690): for the library's own construction of an object that the code
    of the class's Program makes itself (a new expression whose class an AOT build resolves at run time, the
    instance of a Program's exec class), which is a hand-out of that Program, as an object made with new is

    @param cls the class of the object
    @param args the arguments of the constructor, or nullptr
    @param xsink for the exception

    @return the object, or nullptr with an exception raised
*/
DLLLOCAL QoreObject* qore_class_exec_own_constructor(const QoreClass& cls, const QoreListNode* args,
        ExceptionSink* xsink);

//! Returns the Program that a call of a function runs in; \a holder keeps that Program for the call
/** A user function runs in the Program that defined it, as a method runs in the source Program of its class (see
    qore_get_method_pgm_context()): a module function called from another Program runs in the module's Program.  A
    function with only builtin variants runs in \a call_pgm, the Program the call is made in (its explicit Program,
    if any, otherwise the caller's), which must stay allocated while the call is made, or nullptr for the current
    Program.  \a variant is the variant of the call if it is known; otherwise the Program of the function's user
    variants is used, as all of them are defined by one Program.

    @return the Program to run the call in, or nullptr with an exception raised in the holder's sink if the Program
    that defined the function is being deleted

    The holder must be declared before the helper that enters the Program returned.
*/
DLLLOCAL QoreProgram* qore_get_function_pgm_context(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, QoreSourceProgramHolder& holder, QoreProgram* call_pgm);

//! Calls the code that the member \a nme of \a self holds (a closure or a call reference) with \a args, whose values
//! a call gave (see qore_class_private::evalMethodGivenArgs()): the code's parameters take them over (issue #5958)
/** @return true if the member holds such code and it was called, or if reading the member raised an exception; the
    result is then in \a rv; false if the member holds no code, which is then called as evalMethod() calls it

    Defined in QoreClassGivenArgs.cpp, outside the single compilation unit of libqore
*/
DLLLOCAL bool qore_class_eval_member_code_given_args(const qore_class_private& qcp, QoreObject* self,
        const char* nme, QoreListNode* args, const qore_class_private* class_ctx, ExceptionSink* xsink, QoreValue& rv);

//! calls the call reference @a ref with the temporary argument list @a args that the caller owns, whose values the
//! parameters of a closure or of a reference to user code take over (issue #5882); defined in QoreClassGivenArgs.cpp
DLLLOCAL QoreValue qore_invoke_call_ref_given_args(const ResolvedCallReferenceNode* ref, QoreListNode* args,
        ExceptionSink* xsink);

static QORE_INTERN_ALWAYS_INLINE bool qore_owner_rules_active(const qore_class_private* class_ctx) {
    assert(class_ctx);
    if (!__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)) {
        return false;
    }
    // the rules of sandboxed code apply to every class while code is sandboxed; else only the rule of the objects with
    // lent state can apply, to the code of a class whose source Program restricted a lent domain
    if (qore_sandboxed_code_present.load(std::memory_order_relaxed)) {
        return true;
    }
    const std::atomic<bool>* gate = class_ctx->lent_gate.get();
    return gate && gate->load(std::memory_order_relaxed);
}

//! Returns true if the lent-domain gate of the class is set (qore_class_private::lent_gate; qore#8007): its source
//! Program restricted a domain that a host grant lends, so its code is subject to the owner rule of objects with lent
//! state
static QORE_INTERN_ALWAYS_INLINE bool qore_class_lent_gated(const qore_class_private& cls) {
    if (!__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)) {
        return false;
    }
    const std::atomic<bool>* gate = cls.lent_gate.get();
    return gate && gate->load(std::memory_order_relaxed);
}

class qore_class_private_holder {
    //! the class pointer (handle) to release, if the object was created with one
    /** the pointer is tracked separately from the private data, as it can be a wrapper for a class imported into
        a Program, in which case the pointer reference has to be released as well
    */
    QoreClass* qc = nullptr;
    qore_class_private* c;

public:
    DLLLOCAL qore_class_private_holder(QoreClass* n_c) : qc(n_c), c(qore_class_private::get(*n_c)) {
    }

    DLLLOCAL qore_class_private_holder(qore_class_private* n_c) : c(n_c) {
    }

    DLLLOCAL ~qore_class_private_holder() {
        if (qc) {
            qore_class_private::derefClass(*qc, true, false, true);
        } else if (c) {
            c->deref(true, c->takeWrapperVarRef(*c->cls), true);
        }
    }

    DLLLOCAL qore_class_private* operator*() {
        return c;
    }

    DLLLOCAL QoreClass* release() {
        if (qc) {
            QoreClass* rv = qc;
            qc = nullptr;
            c = nullptr;
            return rv;
        }
        if (c) {
            QoreClass* rv = c->cls;
            c = nullptr;
            return rv;
        }
        return nullptr;
    }
};

class qore_method_private {
public:
    const QoreClass* parent_class;
    MethodFunctionBase* func;
    bool static_flag, all_user;
    //! true if the method is copy(), which a call runs as the copy of the object (QoreClass::execCopy()), decided
    //! from its name when the method is created, so that a call does not compare the name (issue #8060)
    bool copy_flag;
    //! the order in which the method was declared; the methods of a class are enumerated in this order (issue #7169)
    /** The method maps of a class are hash maps, whose iteration order depends on the number of times that the
        class was copied (a copy inserts the methods in the order of the map that it copies), so the order of a
        class that was copied once more is another one, as is that of a class that is compiled.  A method that is
        copied keeps the sequence of the method that it is copied from.
    */
    uint64_t decl_seq;

    DLLLOCAL qore_method_private(const QoreClass* n_parent_class, MethodFunctionBase* n_func, bool n_static)
            : parent_class(n_parent_class), func(n_func), static_flag(n_static), all_user(true),
            copy_flag(!strcmp(n_func->getName(), "copy")), decl_seq(nextDeclSeq()) {
        assert(parent_class == n_func->getClass());
    }

    //! returns true if the method is copy(), which a call runs as the copy of the object (see copy_flag)
    DLLLOCAL static bool isCopy(const QoreMethod& m) {
        return m.priv->copy_flag;
    }

    //! returns the next declaration sequence number
    DLLLOCAL static uint64_t nextDeclSeq();

    //! reserves \a n declaration sequence numbers and returns the first of them
    /** The loader of an AOT image gives the methods that it creates the sequence numbers of their declaration order
        from such a block (see qore_class_private::addUserMethod()), so that the methods created after them have
        greater ones
    */
    DLLLOCAL static uint64_t reserveDeclSeq(uint64_t n);

    //! returns the declaration sequence number of the method
    DLLLOCAL static uint64_t getDeclSeq(const QoreMethod& m) {
        return m.priv->decl_seq;
    }

    //! returns the function of the method
    DLLLOCAL static const MethodFunctionBase* getMethodFunction(const QoreMethod& m) {
        return m.priv->func;
    }

    DLLLOCAL ~qore_method_private() {
        func->deref();
    }

    DLLLOCAL void setBuiltin() {
        if (all_user)
            all_user = false;
    }

    DLLLOCAL bool isUniquelyUser() const {
        return all_user;
    }

    DLLLOCAL bool isAbstract() const {
        return func->isAbstract();
    }

    DLLLOCAL int addUserVariant(MethodVariantBase* variant) {
        return func->parseAddUserMethodVariant(variant);
    }

    DLLLOCAL void addBuiltinVariant(MethodVariantBase* variant) {
        setBuiltin();
        func->addBuiltinMethodVariant(variant);
    }

    DLLLOCAL MethodFunctionBase* getFunction() const {
        return const_cast<MethodFunctionBase*>(func);
    }

    DLLLOCAL static const QoreMethod* resolveVariantMethod(const QoreMethod& method,
            const AbstractQoreFunctionVariant* variant) {
        assert(variant);
        const QoreMethod* variant_method = METHVB_const(variant)->method();
        if (variant_method == &method) {
            return &method;
        }

        const MethodFunctionBase* owner_func = method.priv->func->findVariantOwnerFunction(variant);
        if (!owner_func) {
            return variant_method;
        }

        const QoreClass* owner_class = owner_func->getClass();
        if (!owner_class) {
            return variant_method;
        }

        const qore_class_private* owner_priv = qore_class_private::get(*owner_class);
        const QoreMethod* mapped = owner_func->isStatic()
            ? owner_priv->findLocalCommittedStaticMethod(owner_func->getName())
            : owner_priv->findLocalCommittedMethod(owner_func->getName());
        return mapped ? mapped : variant_method;
    }

    DLLLOCAL const char* getName() const {
        return func->getName();
    }

    DLLLOCAL const std::string& getNameStr() const {
        return func->getNameStr();
    }

    DLLLOCAL int parseInit();

    DLLLOCAL int parseInitStatic() {
        assert(static_flag);
        int err = func->parseInit();
        // make sure the method doesn't override a "final" method in a base class
        if (func->checkFinal() && !err) {
            err = -1;
        }
        return err;
    }

    DLLLOCAL const QoreTypeInfo* getUniqueReturnTypeInfo() const {
        return func->getUniqueReturnTypeInfo();
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL bool evalConstructorWithPolicy(LexicalSemanticPolicy policy, Args&&... args) {
        if constexpr (Lexical) return evalConstructor(policy, std::forward<Args>(args)...);
        else return evalConstructor(std::forward<Args>(args)...);
    }

    DLLLOCAL bool evalConstructor(const AbstractQoreFunctionVariant* variant, QoreObject* self,
            const QoreListNode* args, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink,
            bool tmp_args = false) {
        return CONMF(func)->evalConstructor(variant, *parent_class, self, args, parent_class->priv->scl, bceal, rc, xsink,
            tmp_args);
    }

    DLLLOCAL bool evalConstructor(LexicalSemanticPolicy policy, const AbstractQoreFunctionVariant* variant, QoreObject* self,
            const QoreListNode* args, BCEAList* bceal, RuntimeConfig& rc, ExceptionSink* xsink,
            bool tmp_args = false) {
        return CONMF(func)->evalConstructor(policy, variant, *parent_class, self, args, parent_class->priv->scl, bceal, rc, xsink,
            tmp_args);
    }

    DLLLOCAL bool evalCopy(QoreObject* self, QoreObject* old, RuntimeConfig& rc, ExceptionSink* xsink) const {
        return COPYMF(func)->evalCopy(*parent_class, self, old, parent_class->priv->scl, rc, xsink);
    }

    DLLLOCAL bool evalCopy(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
            RuntimeConfig& rc, ExceptionSink* xsink) const {
        return COPYMF(func)->evalCopy(policy, *parent_class, self, old, parent_class->priv->scl, rc, xsink);
    }

    DLLLOCAL bool evalBaseClassCopy(LexicalSemanticPolicy policy, QoreObject* self, QoreObject* old,
            RuntimeConfig& rc, ExceptionSink* xsink) const {
        return COPYMF(func)->evalCopy(policy, *parent_class, self, old, nullptr, rc, xsink);
    }

    DLLLOCAL bool evalBaseClassCopy(QoreObject* self, QoreObject* old, RuntimeConfig& rc,
            ExceptionSink* xsink) const {
        return COPYMF(func)->evalCopy(*parent_class, self, old, nullptr, rc, xsink);
    }

    DLLLOCAL void evalDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const {
        DESMF(func)->evalDestructor(*parent_class, self, rc, xsink);
    }

    DLLLOCAL void evalSystemDestructor(QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) const {
        // execute function directly
        DESMF(func)->evalDestructor(*parent_class, self, rc, xsink);
    }

    DLLLOCAL void evalSystemConstructor(QoreObject* self, int code, va_list args) const {
        BSYSCONB(func)->eval(*parent_class, self, code, args);
    }

    DLLLOCAL QoreValue eval(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const {
        if (!static_flag) {
            assert(self);
            return NMETHF(func)->evalMethod(xsink, rc, 0, self, args, cctx, pgm_ctx,
                explicit_type_param_instantiation);
        }
        // issue #5769: a static method called through an object (self.method() in a method) has the object's type as
        // its receiver, as a normal method does, so the type parameters of a generic class that the object's class
        // inherits a specialization of are substituted when the variant is resolved at run time
        return SMETHF(func)->evalMethod(xsink, rc, 0, args, cctx, pgm_ctx,
            receiver_type_info ? receiver_type_info : (self ? qore_get_object_receiver_type_info(self) : nullptr),
            explicit_type_param_instantiation);
    }

    DLLLOCAL QoreValue eval(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const {
        if (!static_flag) {
            assert(self);
            return NMETHF(func)->evalMethod(policy, xsink, rc, 0, self, args, cctx, pgm_ctx,
                explicit_type_param_instantiation);
        }
        // issue #5769: a static method called through an object (self.method() in a method) has the object's type as
        // its receiver, as a normal method does, so the type parameters of a generic class that the object's class
        // inherits a specialization of are substituted when the variant is resolved at run time
        return SMETHF(func)->evalMethod(policy, xsink, rc, 0, args, cctx, pgm_ctx,
            receiver_type_info ? receiver_type_info : (self ? qore_get_object_receiver_type_info(self) : nullptr),
            explicit_type_param_instantiation);
    }

    DLLLOCAL QoreValue evalTmpArgs(ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx = nullptr, const AbstractQoreFunctionVariant* variant = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const {
        if (!static_flag) {
            assert(self);
            return NMETHF(func)->evalMethodTmpArgs(xsink, rc, variant, self, args, cctx,
                explicit_type_param_instantiation, resolved_variant);
        }
        // issue #5769: see eval()
        return SMETHF(func)->evalMethodTmpArgs(xsink, rc, variant, args, cctx,
            receiver_type_info ? receiver_type_info : (self ? qore_get_object_receiver_type_info(self) : nullptr),
            explicit_type_param_instantiation, resolved_variant);
    }

    DLLLOCAL QoreValue evalTmpArgs(LexicalSemanticPolicy policy, ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self, QoreListNode* args,
            const qore_class_private* cctx = nullptr, const AbstractQoreFunctionVariant* variant = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) const {
        if (!static_flag) {
            assert(self);
            return NMETHF(func)->evalMethodTmpArgs(policy, xsink, rc, variant, self, args, cctx,
                explicit_type_param_instantiation, resolved_variant);
        }
        // issue #5769: see eval()
        return SMETHF(func)->evalMethodTmpArgs(policy, xsink, rc, variant, args, cctx,
            receiver_type_info ? receiver_type_info : (self ? qore_get_object_receiver_type_info(self) : nullptr),
            explicit_type_param_instantiation, resolved_variant);
    }

    DLLLOCAL QoreValue evalPseudoMethod(RuntimeConfig& rc, const AbstractQoreFunctionVariant* variant,
            const QoreValue n,
            const QoreListNode* args, ExceptionSink* xsink) const {
        //QORE_TRACE("qore_method_private::evalPseudoMethod()");

        assert(!static_flag);

        QoreValue rv = NMETHF(func)->evalPseudoMethod(xsink, rc, variant, n, args);
        printd(5, "qore_method_private::evalPseudoMethod() %s::%s() returning type: %s\n", parent_class->getName(),
            getName(), rv.getTypeName());
        return rv;
    }

    DLLLOCAL QoreValue evalPseudoMethod(LexicalSemanticPolicy policy, RuntimeConfig& rc, const AbstractQoreFunctionVariant* variant,
            const QoreValue n,
            const QoreListNode* args, ExceptionSink* xsink) const {
        //QORE_TRACE("qore_method_private::evalPseudoMethod()");

        assert(!static_flag);

        QoreValue rv = NMETHF(func)->evalPseudoMethod(policy, xsink, rc, variant, n, args);
        printd(5, "qore_method_private::evalPseudoMethod() %s::%s() returning type: %s\n", parent_class->getName(),
            getName(), rv.getTypeName());
        return rv;
    }

    DLLLOCAL QoreValue evalNormalVariant(QoreObject* self, RuntimeConfig& rc, const QoreExternalMethodVariant* ev,
            const QoreListNode* args, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr) const;

    DLLLOCAL QoreValue evalNormalVariant(LexicalSemanticPolicy policy, QoreObject* self, RuntimeConfig& rc, const QoreExternalMethodVariant* ev,
            const QoreListNode* args, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalNormalVariantImpl(LexicalSemanticPolicy policy, QoreObject* self, RuntimeConfig& rc, const QoreExternalMethodVariant* ev,
            const QoreListNode* args, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr) const;

    // returns the lowest access code for all variants
    DLLLOCAL ClassAccess getAccess() const;

    //! raises a parse error and returns -1 if the gate method would replace a final gate that its class inherits
    /** (qore#9375)
    */
    DLLLOCAL int parseCheckFinalGate(const QoreProgramLocation& loc) const;

    // returns the lowest access code for all variants including uncommitted variants
    DLLLOCAL static ClassAccess getAccess(const QoreMethod& m) {
        return m.priv->getAccess();
    }

    DLLLOCAL static QoreValue evalNormalVariant(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self,
            const QoreExternalMethodVariant* ev, const QoreListNode* args,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->evalNormalVariant(self, rc, ev, args, xsink, explicit_type_param_instantiation,
            receiver_type_info);
    }

    DLLLOCAL static QoreValue evalNormalVariant(LexicalSemanticPolicy policy, const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self,
            const QoreExternalMethodVariant* ev, const QoreListNode* args,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->evalNormalVariant(policy, self, rc, ev, args, xsink, explicit_type_param_instantiation,
            receiver_type_info);
    }

    DLLLOCAL static QoreValue evalPseudoMethod(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args) {
        return m.priv->evalPseudoMethod(rc, variant, n, args, xsink);
    }

    DLLLOCAL static QoreValue evalPseudoMethod(LexicalSemanticPolicy policy, const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            const AbstractQoreFunctionVariant* variant, const QoreValue n, const QoreListNode* args) {
        return m.priv->evalPseudoMethod(policy, rc, variant, n, args, xsink);
    }

    DLLLOCAL static QoreValue eval(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
            const QoreListNode* args, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->eval(xsink, rc, self, args, cctx, pgm_ctx, receiver_type_info,
            explicit_type_param_instantiation);
    }

    DLLLOCAL static QoreValue eval(LexicalSemanticPolicy policy, const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self,
            const QoreListNode* args, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->eval(policy, xsink, rc, self, args, cctx, pgm_ctx, receiver_type_info,
            explicit_type_param_instantiation);
    }

    //! as eval(), with a temporary argument list that the caller owns, whose values the parameters take over, as the
    //! AST interpreter's call moves its evaluated arguments into the parameters (issue #5882)
    DLLLOCAL static QoreValue evalGivenArgs(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self, QoreListNode* args, const qore_class_private* cctx = nullptr,
            QoreProgram* pgm_ctx = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        qore_method_private* priv = m.priv;
        if (!priv->static_flag) {
            assert(self);
            return NMETHF(priv->func)->evalMethodGivenArgs(xsink, rc, nullptr, self, args, cctx, pgm_ctx);
        }
        // as eval(): the receiver of a static method called through an object is the object's type (issue #5769)
        return SMETHF(priv->func)->evalMethodGivenArgs(xsink, rc, nullptr, args, cctx, pgm_ctx,
            self ? qore_get_object_receiver_type_info(self) : nullptr);
    }

    //! as evalGivenArgs(), for a static method called with the receiver \a receiver_type_info (qore#6285)
    DLLLOCAL static QoreValue evalStaticGivenArgs(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreListNode* args, const qore_class_private* cctx, QoreProgram* pgm_ctx,
            const QoreTypeInfo* receiver_type_info) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        qore_method_private* priv = m.priv;
        assert(priv->static_flag);
        return SMETHF(priv->func)->evalMethodGivenArgs(xsink, rc, nullptr, args, cctx, pgm_ctx, receiver_type_info);
    }

    DLLLOCAL static QoreValue evalTmpArgs(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self,
            QoreListNode* args, const qore_class_private* cctx = nullptr,
            const AbstractQoreFunctionVariant* variant = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->evalTmpArgs(xsink, rc, self, args, cctx, variant, receiver_type_info,
            explicit_type_param_instantiation, resolved_variant);
    }

    DLLLOCAL static QoreValue evalTmpArgs(LexicalSemanticPolicy policy, const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self,
            QoreListNode* args, const qore_class_private* cctx = nullptr,
            const AbstractQoreFunctionVariant* variant = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            const AbstractQoreFunctionVariant** resolved_variant = nullptr) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        return m.priv->evalTmpArgs(policy, xsink, rc, self, args, cctx, variant, receiver_type_info,
            explicit_type_param_instantiation, resolved_variant);
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL static QoreValue evalWithPolicy(LexicalSemanticPolicy policy, Args&&... args) {
        if constexpr (Lexical) {
            return eval(policy, std::forward<Args>(args)...);
        } else {
            return eval(std::forward<Args>(args)...);
        }
    }

    //! calls the static method @a m through the object @a self (o.s()), as eval() does, checking the object after the
    //! arguments: arguments that deleted it raise the error of a method call on a deleted object (issue #6056)
    /** Not for a call through self without an object (s() in a method), which calls the static method whatever the
        arguments did to the object; the variant is resolved with the arguments first, as for a method call
        (qore_object_private::startCall())
    */
    template <bool Lexical>
    DLLLOCAL static QoreValue evalStaticOnObject(LexicalSemanticPolicy policy, const QoreMethod& m,
            ExceptionSink* xsink, RuntimeConfig& rc, QoreObject* self, const QoreListNode* args,
            const qore_class_private* cctx, QoreProgram* pgm_ctx,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        assert(m.priv->static_flag);
        if constexpr (Lexical) {
            return SMETHF(m.priv->func)->evalMethod(policy, xsink, rc, nullptr, args, cctx, pgm_ctx,
                qore_get_object_receiver_type_info(self), explicit_type_param_instantiation, self);
        } else {
            return SMETHF(m.priv->func)->evalMethod(xsink, rc, nullptr, args, cctx, pgm_ctx,
                qore_get_object_receiver_type_info(self), explicit_type_param_instantiation, self);
        }
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL static QoreValue evalTmpArgsWithPolicy(LexicalSemanticPolicy policy, Args&&... args) {
        if constexpr (Lexical) {
            return evalTmpArgs(policy, std::forward<Args>(args)...);
        } else {
            return evalTmpArgs(std::forward<Args>(args)...);
        }
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL static QoreValue evalNormalVariantWithPolicy(LexicalSemanticPolicy policy, Args&&... args) {
        if constexpr (Lexical) {
            return evalNormalVariant(policy, std::forward<Args>(args)...);
        } else {
            return evalNormalVariant(std::forward<Args>(args)...);
        }
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL static QoreValue evalPseudoMethodWithPolicy(LexicalSemanticPolicy policy, Args&&... args) {
        if constexpr (Lexical) {
            return evalPseudoMethod(policy, std::forward<Args>(args)...);
        } else {
            return evalPseudoMethod(std::forward<Args>(args)...);
        }
    }

    //! evaluates a named call of the method whose variant is resolved at run time by parameter name; the arguments
    //! are in source order with the names in "arg_names" and are evaluated by the call (tmp_args false) or temporary
    //! values that the caller keeps
    /** @param self the object of a call of a normal method; for a static method, the object of a call through an
        object, if any
    */
    DLLLOCAL static QoreValue evalNamed(const QoreMethod& m, ExceptionSink* xsink, RuntimeConfig& rc,
            QoreObject* self, const QoreListNode* args, bool tmp_args, const qore_class_private* cctx,
            const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            const name_vec_t& arg_names, LexicalSemanticPolicy policy = {}, QoreProgram* pgm_ctx = nullptr,
            bool check_receiver = false) {
        assert(!qore_class_private::isSpecialLifecycleMethod(m));
        const qore_method_private* p = m.priv;
        if (!p->static_flag) {
            assert(self);
            return tmp_args
                ? NMETHF(p->func)->evalMethodTmpArgsNamed(xsink, rc, self, const_cast<QoreListNode*>(args), cctx,
                    explicit_type_param_instantiation, arg_names, policy, pgm_ctx)
                : NMETHF(p->func)->evalMethodNamed(xsink, rc, self, args, cctx, explicit_type_param_instantiation,
                    arg_names, policy, pgm_ctx);
        }
        // issue #5769: see eval()
        if (!receiver_type_info && self) {
            receiver_type_info = qore_get_object_receiver_type_info(self);
        }
        // a call through an object checks it after the arguments (issue #6056)
        QoreObject* check_self = check_receiver ? self : nullptr;
        return tmp_args
            ? SMETHF(p->func)->evalMethodTmpArgsNamed(xsink, rc, const_cast<QoreListNode*>(args), cctx,
                receiver_type_info, explicit_type_param_instantiation, arg_names, policy, pgm_ctx, check_self)
            : SMETHF(p->func)->evalMethodNamed(xsink, rc, args, cctx, receiver_type_info,
                explicit_type_param_instantiation, arg_names, policy, pgm_ctx, check_self);
    }

    DLLLOCAL static qore_method_private* get(QoreMethod& m) {
        return m.priv;
    }

    DLLLOCAL static const qore_method_private* get(const QoreMethod& m) {
        return m.priv;
    }
};

//! Returns the variant that every call of \a method resolves to, or nullptr if the method has more than one variant or
//! inherits variants that a call could resolve to as well (qore#8255)
/** The JIT takes it as the variant of a call of the method whose variant is not resolved when the call is parsed (the
    arguments of the call have types known only at run time); the fast entry of the variant is called only with the
    arguments that it takes as they are (checked when the call runs), and any other call takes the runtime path, which
    selects and binds the variant as before
*/
DLLLOCAL inline const AbstractQoreFunctionVariant* qore_method_single_call_variant(const QoreMethod& method) {
    const MethodFunctionBase* func = qore_method_private::get(method)->getFunction();
    return func && func->hasSingleCallVariant() ? func->first() : nullptr;
}

template <class T>
class PrivateIteratorBase {
public:
    DLLLOCAL PrivateIteratorBase(const T& obj) : obj(obj), i(obj.end()) {
    }

    DLLLOCAL bool next() {
        if (i == obj.end()) {
            i = obj.begin();
        } else {
            ++i;
        }
        return (i != obj.end());
    }

    //! returns true if the iterator is pointing at a valid element
    DLLLOCAL bool valid() const {
        return i != obj.end();
    }

protected:
    const T& obj;
    typename T::const_iterator i;
};

template <class T, class U>
class PrivateMemberIteratorBase : public PrivateIteratorBase<typename T::member_list_t> {
public:
    DLLLOCAL PrivateMemberIteratorBase(const typename T::member_list_t& obj)
            : PrivateIteratorBase<typename T::member_list_t>(obj) {
    }

    DLLLOCAL const U& getMember() const {
        assert(this->valid());
        return *reinterpret_cast<const U*>(this->i->second);
    }

    DLLLOCAL const char* getName() const {
        assert(this->valid());
        return this->i->first;
    }
};

//! Collects the builtin classes that a module commits into namespaces during its initialization (issue #6422)
/** They become reachable by code in other threads when the initialization returns (commit()); nested module loads
    stack
*/
class QoreModuleInitClassesHelper {
public:
    DLLLOCAL QoreModuleInitClassesHelper();
    DLLLOCAL ~QoreModuleInitClassesHelper();

    //! marks the classes as reachable; called when the module's initialization has returned without an error
    DLLLOCAL void commit();

private:
    std::vector<qore_class_private*> classes;
    std::vector<qore_class_private*>* prev;
};

//! Sets the private variants that the variant search made in its scope may select (see QoreSandboxSuperCall)
class QoreSandboxSuperCallHelper {
public:
    DLLLOCAL QoreSandboxSuperCallHelper(const QoreSandboxSuperCall& sc)
            : old(qore_class_private::setSandboxSuperCall(sc)) {
    }

    DLLLOCAL ~QoreSandboxSuperCallHelper() {
        qore_class_private::setSandboxSuperCall(old);
    }

private:
    QoreSandboxSuperCall old;
};

//! Sets the private variants that the variant search of a call being parsed may select: only the search of that call
//! (FunctionCallBase::parseArgsVariant()), after its arguments are parsed, uses them (qore#6843)
class QoreSandboxSuperCallParseHelper {
public:
    DLLLOCAL QoreSandboxSuperCallParseHelper(const void* node, const QoreSandboxSuperCall& sc)
            : old(qore_class_private::setSandboxSuperCallPending({node, sc})) {
    }

    DLLLOCAL ~QoreSandboxSuperCallParseHelper() {
        qore_class_private::setSandboxSuperCallPending(old);
    }

private:
    QoreSandboxSuperCallPending old;
};

#endif
