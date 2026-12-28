/* -*- indent-tabs-mode: nil -*- */
/*
    RuntimeConfig.h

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

#ifndef _QORE_INTERN_RUNTIMECONFIG_H
#define _QORE_INTERN_RUNTIMECONFIG_H

#include <qore/RuntimeConfig.h>

/**
 * @brief Runtime configuration passed through the evaluation call chain.
 *
 * This class holds pointers to runtime context that would otherwise
 * be looked up from thread-local storage (TLS) on each access. By passing
 * this explicitly through evalImpl() calls, we can:
 * 1. Reduce TLS lookups (important for performance)
 * 2. Enable future JIT compilation where TLS access is expensive
 *
 * Fields may be nullptr in some contexts (e.g., during module loading before
 * thread-local program data is set up). Code using RuntimeConfig must handle
 * nullptr gracefully or fall back to TLS-based lookups when needed.
 */
class ExceptionSink;
struct QoreCallRefCreatorOptions;

class RuntimeConfig::Impl {
public:
    //! Current program being executed
    QoreProgram* pgm = nullptr;

    //! Current source location for error reporting
    const QoreProgramLocation* loc = nullptr;

    //! Current statement being executed
    const AbstractStatement* stmt = nullptr;

    //! Current parse options
    QoreParseOptions po;

    //! Thread-local program data (may be nullptr during initialization)
    ThreadLocalProgramData* tlpd = nullptr;

    //! the effective parse options of the context that created a call reference whose call is pending on the
    //! thread, or nullptr (see QoreCallReferenceCallHelper)
    const QoreCallRefCreatorOptions* call_ref_creator = nullptr;
    //! the arguments of the pending call of a call reference
    const QoreListNode* call_ref_args = nullptr;
    //! true if the pending call of a call reference is made by library code for a reference that the code of a
    //! library module did not create (qore#9172; see QoreCallReferenceCallHelper)
    bool call_ref_foreign = false;

    //! Current object context (if in method)
    QoreObject* obj = nullptr;

    //! Current class context (if in method or class code)
    const qore_class_private* cls = nullptr;

    //! Current stack location for debugging
    const QoreStackLocation* stack_loc = nullptr;

    //! Current return type info
    const QoreTypeInfo* return_type_info = nullptr;

    //! Current runtime flags
    q_rt_flags_t rtflags = 0;

    //! Current implicit element offset ($#)
    int element = 0;

    //! Current closure environment
    const QoreClosureBase* closure_env = nullptr;

    //! the thread's call site slot, for the thread's own RuntimeConfig (see QoreRcCallSiteHelper), otherwise nullptr
    const QoreProgramLocation** call_site_ptr = nullptr;

    //! Check if this RuntimeConfig has valid thread-local program data
    bool hasThreadLocalData() const {
        return tlpd != nullptr;
    }

    //! Check if this RuntimeConfig is valid for runtime operations
    bool isValid() const {
        return pgm != nullptr;
    }
};

/**
 * @brief Get the current runtime configuration from thread-local storage.
 *
 * This function captures the current runtime context from TLS into a
 * RuntimeConfig struct. It should be called at entry points (like
 * AbstractQoreNode::eval()) and the result passed through the call chain.
 *
 * @return RuntimeConfig populated with current TLS values
 */
DLLLOCAL RuntimeConfig rc_get_current();

/**
 * @brief Get a minimal RuntimeConfig for parse-time constant folding.
 *
 * This returns a RuntimeConfig with minimal initialization suitable for
 * evaluating constant expressions at parse time. Unlike rc_get_current(),
 * this does not access TLS and can be used safely during parsing.
 *
 * The returned RuntimeConfig has:
 * - pgm set to the current parse program (if available)
 * - Other fields set to nullptr or default values
 *
 * @return RuntimeConfig suitable for parse-time evaluation
 */
DLLLOCAL RuntimeConfig rc_get_parse_time();

/**
 * @brief Get a reference to the thread-local RuntimeConfig updated with current values.
 *
 * This version avoids stack allocation by using a thread-local RuntimeConfig.
 * Use this in hot paths where stack space is at a premium (e.g., deep recursion).
 *
 * @warning The returned reference is only valid until the next call to this function
 * on the same thread. Do not store the reference across calls.
 *
 * @return Reference to thread-local RuntimeConfig with current values
 */
DLLLOCAL RuntimeConfig& rc_get_current_ref();

//! sets the fields of \a rc that rc_get_current_ref() takes from the current thread's data, with one lookup of it
/** The Program, its thread-local data, the object and class context, the stack location and the return type
    (qore#7336); defined in thread.cpp, which holds the thread's data

    @return false (and \a rc unchanged) if the current thread has no Qore thread data
*/
DLLLOCAL bool rc_set_current_from_thread(RuntimeConfig& rc);

//! returns the current Program from a RuntimeConfig that rc_get_current_ref() returned, without a call
/** rc_get_current_ref() always sets the Program in the thread-local RuntimeConfig, so its implementation exists
*/
DLLLOCAL inline QoreProgram* rc_get_current_program(const RuntimeConfig& rc) {
    assert(rc.impl);
    return rc.impl->pgm;
}

/**
 * @brief Get a direct reference to the thread-local RuntimeConfig.
 *
 * This returns a reference to the authoritative TLS RuntimeConfig that stores
 * runtime location, statement, and parse options. Use this for direct updates
 * instead of calling separate TLS update functions.
 *
 * @return Reference to the thread-local RuntimeConfig
 */
DLLLOCAL RuntimeConfig& rc_get_tls_ref();

//! Gives the call-reference code direct access to the data of a RuntimeConfig, so that the pending call of a call
//! reference is checked with a plain load on every call (see QoreCallReferenceCallHelper)
class RuntimeConfigCallRefAccess {
public:
    DLLLOCAL static RuntimeConfig::Impl& impl(RuntimeConfig& rc) {
        return *rc.impl;
    }
};

//! call flag that the constructors of CodeEvaluationHelper set, never a caller: the frame took the location of a call
//! expression that names the called code (see QoreCallerCode::setWritten())
/** Outside QRFV_MASK (see QCEF_DEFER_DOMAIN_PO).  A bit of the call flags, as the flags of the frame that are members
    fill their words: another member would make the stack frame of every call larger
*/
#define QCEF_WRITTEN_CALL (1u << 10)

//! call flag of CodeEvaluationHelper for the call of a builtin destructor, which does not check the stack
/** Where the check fails, the destructor would not run, and a lock that it releases (that of an AutoLock object) would
    stay locked.  A builtin destructor is native code, for which the stack guard is there, and the deletions that it
    makes beyond the stack limit do not nest (see RObject::deleteOrDefer()).  It is called also where a sandbox's stack
    is closed: it releases what the object holds, and takes nothing.  Only the check of the call itself is left
    out: the %Qore code that the call runs (that of a Program that the thread enters for it, or code that the destructor
    calls) checks the stack as any other.
*/
#define QCEF_BUILTIN_DESTRUCTOR (1u << 11)

//! Takes the pending call of a call reference on the thread of \a rc, if any
/** The first call set up takes it, whatever its arguments, so that it never applies to a later call; the effective
    parse options of the context that created the reference are returned only if the call is made with the arguments
    of the reference's call, otherwise the call is checked against its caller, the stricter check

    @param call_flags QCEF_WRITTEN_CALL is removed if a call of a reference is pending: the call that takes it is not one
    that names the called code

    @return the effective parse options of the context that created the call reference, or nullptr if the call is not
    the reference's call
*/
DLLLOCAL inline const QoreCallRefCreatorOptions* rc_take_call_reference_call(RuntimeConfig& rc,
        const QoreListNode* args, bool* foreign = nullptr, unsigned* call_flags = nullptr) {
    RuntimeConfig::Impl& i = RuntimeConfigCallRefAccess::impl(rc);
    const QoreCallRefCreatorOptions* creator = i.call_ref_creator;
    if (!creator) {
        return nullptr;
    }
    const QoreListNode* marked_args = i.call_ref_args;
    const bool marked_foreign = i.call_ref_foreign;
    i.call_ref_creator = nullptr;
    i.call_ref_args = nullptr;
    i.call_ref_foreign = false;
    if (call_flags) {
        *call_flags &= ~QCEF_WRITTEN_CALL;
    }
    if (marked_args != args) {
        return nullptr;
    }
    // the call of library code for a reference that other code created (qore#9172)
    if (foreign) {
        *foreign = marked_foreign;
    }
    return creator;
}

/**
 * @brief Get the data of the thread-local RuntimeConfig (rc_get_tls_ref()), which stays in place for the life of the
 * thread; for code that updates it on every switch of the thread's Program
 */
DLLLOCAL RuntimeConfig::Impl* rc_get_tls_impl();

/**
 * @brief Sync runtime config changes back to thread-local storage.
 *
 * Call this when the RuntimeConfig has been modified and those changes
 * need to be reflected in TLS (e.g., for nested eval calls that don't
 * use RuntimeConfig).
 *
 * @param rc The RuntimeConfig to sync to TLS
 */
DLLLOCAL void rc_sync_to_thread(const RuntimeConfig& rc);

//! Sets the thread's call site slot in the thread's RuntimeConfig, or clears it with nullptr
/** Called on the thread when its thread data is created and before it is deleted; see QoreRcCallSiteHelper
*/
DLLLOCAL void rc_tls_set_call_site_ptr(const QoreProgramLocation** call_site_ptr);

//! Sets the implicit element of the thread's RuntimeConfig and returns the old one
/** The element is read and written directly in the thread's RuntimeConfig data, which is constant-initialized and needs
    none of the set-up of rc_get_tls_ref(): the implicit element is set and restored for each element of a map, select
    or streaming operator whose code reads it (qore#5694)
*/
DLLLOCAL int rc_tls_swap_element(int element);

//! Sets the location of a call for the call stack frame of the called code for the helper's lifetime
/** A call node sets it immediately before the code that creates the frame of the called code, after evaluating any
    expression that it evaluates before the call, such as the object of a method call; the frame takes it (see
    take_runtime_call_location()), so that each frame's location is the location of its call expression, and it is
    cleared after the call, also when the call was not made, so that a call site never applies to another call.  No
    code runs between a call site and the frame that takes it, with two exceptions, which run with no call site
    (QoreHideCallSiteHelper): the member initializers that run before the frame of a constructor, and the code of a
    call reference that a module implements, which creates no frame of its own.  So the call site is clear when a call
    sets it, unless the IR or native instruction of the same call has set it, as when it evaluates the call's node.

    The slot is written through the RuntimeConfig that the call is evaluated with, which is the thread's own, without
    a thread-local lookup, as every call of the AST interpreter sets it; a thread without thread data (a
    RuntimeConfig without the slot) takes the thread-local path.
*/
class QoreRcCallSiteHelper {
public:
    DLLLOCAL QoreRcCallSiteHelper(RuntimeConfig& rc, const QoreProgramLocation* loc) {
        // a call node without a source location, such as a node that AOT-compiled code restores from its image for an
        // expression that it evaluates as an AST, leaves the call site as it is: the native code of the call may have
        // set it, and the first frame that the expression creates takes it (for "getObj().m()", the frame of getObj():
        // AOT locations have lines only, and the call nodes of such expressions get their lines with issue 5745)
        if (!loc || loc == &loc_builtin) {
            return;
        }
        slot = rc.impl ? rc.impl->call_site_ptr : nullptr;
        if (slot) {
            *slot = loc;
        } else {
            td = set_runtime_call_site(loc, prev);
        }
    }

    //! clears the call site, which the frame of the called code has taken if the call was made
    DLLLOCAL ~QoreRcCallSiteHelper() {
        if (slot) {
            *slot = nullptr;
        } else if (td) {
            restore_runtime_call_site(td, prev);
        }
    }

    QoreRcCallSiteHelper(const QoreRcCallSiteHelper&) = delete;
    QoreRcCallSiteHelper& operator=(const QoreRcCallSiteHelper&) = delete;

private:
    const QoreProgramLocation** slot = nullptr;
    const QoreProgramLocation* prev = nullptr;
    void* td = nullptr;
};

/**
 * @brief RAII helper to manage RuntimeConfig and sync on destruction.
 */
//! Raw internal flags access used by call entry and context copies, without public QCF masking.
class QoreRuntimeFlags {
public:
    DLLLOCAL static q_rt_flags_t get(const RuntimeConfig& rc);
    DLLLOCAL static void set(RuntimeConfig& rc, q_rt_flags_t flags);
};

class RuntimeConfigHelper {
public:
    DLLLOCAL RuntimeConfigHelper();
    DLLLOCAL ~RuntimeConfigHelper();

    DLLLOCAL RuntimeConfig& get() { return config; }
    DLLLOCAL const RuntimeConfig& get() const { return config; }

    //! Mark that changes need to be synced back to TLS
    DLLLOCAL void markDirty() { needs_sync = true; }

private:
    RuntimeConfig config;
    bool needs_sync;
};

/**
 * @brief RAII helper to temporarily change location in RuntimeConfig.
 *
 * Defined in AbstractStatement.cpp, its only user, where it is inlined (tools/hot-inlining.txt).
 */
class RuntimeConfigLocationHelper {
public:
    DLLLOCAL RuntimeConfigLocationHelper(RuntimeConfig& rc,
        const QoreProgramLocation* new_loc,
        const AbstractStatement* new_stmt = nullptr,
        bool has_po = false,
        const QoreParseOptions& new_po = QoreParseOptions(),
        ExceptionSink* xsink = nullptr);
    DLLLOCAL ~RuntimeConfigLocationHelper();

private:
    RuntimeConfig& rc;
    const QoreProgramLocation* old_loc;
    const AbstractStatement* old_stmt;
    QoreParseOptions old_po;
    const QoreProgramLocation* tls_old_loc;
    const AbstractStatement* tls_old_stmt;
    QoreParseOptions tls_old_po;
    bool restore_po;
    bool used_swap;
};

/**
 * @brief RAII helper to temporarily change object/class context in RuntimeConfig.
 */
class RuntimeConfigObjectHelper {
public:
    //! Returns the active thread configuration when switching or restoring its object and class together.
    DLLLOCAL static RuntimeConfig::Impl& currentThreadImpl() {
        return rc_get_tls_ref().implRef();
    }

    DLLLOCAL RuntimeConfigObjectHelper(RuntimeConfig& rc,
        QoreObject* new_obj,
        const qore_class_private* new_cls);
    DLLLOCAL ~RuntimeConfigObjectHelper();

private:
    RuntimeConfig& rc;
    QoreObject* old_obj;
    const qore_class_private* old_cls;
};

/**
 * @brief RAII helper to temporarily change closure environment in RuntimeConfig.
 */
class RuntimeConfigClosureHelper {
public:
    DLLLOCAL RuntimeConfigClosureHelper(RuntimeConfig& rc,
        const QoreClosureBase* new_closure_env);
    DLLLOCAL ~RuntimeConfigClosureHelper();

private:
    RuntimeConfig& rc;
    const QoreClosureBase* old_closure_env;
};

/**
 * @brief RAII helper to temporarily change implicit element in RuntimeConfig.
 *
 * This helper updates both the passed RuntimeConfig and tl_runtime_config
 * (the authoritative TLS source) so that code using either mechanism will
 * see the correct element value. This is necessary because method calls may
 * create a new RuntimeConfig via rc_get_current() which reads from TLS.
 */
class RuntimeConfigElementHelper {
public:
    DLLLOCAL RuntimeConfigElementHelper(RuntimeConfig& rc, int new_element);
    DLLLOCAL ~RuntimeConfigElementHelper();

private:
    RuntimeConfig& rc;
    int old_element;
};

/**
 * @brief RAII helper to push/pop stack location in RuntimeConfig and sync to TLS.
 *
 * This helper maintains the call stack in both RuntimeConfig (for fast access)
 * and TLS (for cross-thread stack access via get_all_thread_call_stacks()).
 *
 * Benefits:
 * - Exception reporting can use rc.getStackLocation() directly (avoids TLS read)
 * - Future JIT can keep stack_loc in register
 * - Cross-thread stack access still works via TLS sync
 */
class RuntimeConfigStackHelper {
public:
    /**
     * @brief Push a new stack location.
     *
     * @param rc RuntimeConfig to update
     * @param stack_loc The stack location to push (must outlive this helper)
     */
    DLLLOCAL RuntimeConfigStackHelper(RuntimeConfig& rc, QoreStackLocation* stack_loc);

    /**
     * @brief Pop the stack location and restore previous.
     */
    DLLLOCAL ~RuntimeConfigStackHelper();

private:
    RuntimeConfig& rc;
    const QoreStackLocation* old_stack_loc;
};

#endif // _QORE_INTERN_RUNTIMECONFIG_H
