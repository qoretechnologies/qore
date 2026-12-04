/* -*- indent-tabs-mode: nil -*- */
/*
    RuntimeConfig.cpp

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

#include <qore/Qore.h>
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreAllocFailure.h"

#include <new>
#include <type_traits>

// the state is assigned in place where a RuntimeConfig has one, which cannot fail
static_assert(std::is_trivially_copyable<RuntimeConfig::Impl>::value,
    "the state of a RuntimeConfig is assigned in place without allocation");

//! allocates a copy of the state \a src; the only allocation of a copy of a RuntimeConfig
static RuntimeConfig::Impl* rc_new_impl(const RuntimeConfig::Impl& src) {
#ifdef DEBUG
    if (qore_dbg_runtime_config_copy_fails()) {
        throw std::bad_alloc();
    }
#endif
    return new RuntimeConfig::Impl(src);
}

// A RuntimeConfig that does not own its state is a view of state owned elsewhere: the thread's canonical
// RuntimeConfig (rc_get_tls_ref()) is a view of the thread-local storage that the thread's data (rc_get_tls_impl()) and
// rc_tls_swap_element() use directly, and that stays valid while the exit handlers of the main thread run, after the
// thread-local destructors.  A view therefore never takes or gives up its storage: assigning to it assigns the state
// in place, moving an owner's state to it releases the owner's state, and moving from it leaves it as it is.

//! assigns \a src, or the empty state, to the state of a view in place; the view keeps its call site slot, which is
//! the slot of the thread whose storage it views
static void rc_assign_view_state(RuntimeConfig::Impl& view, const RuntimeConfig::Impl* src) noexcept {
    const QoreProgramLocation** call_site_ptr = view.call_site_ptr;
    view = src ? *src : RuntimeConfig::Impl();
    view.call_site_ptr = call_site_ptr;
}

RuntimeConfig::RuntimeConfig() : impl(new Impl()), owned(true) {
}

RuntimeConfig::RuntimeConfig(Impl* impl, bool owned) : impl(impl), owned(owned) {
}

RuntimeConfig::RuntimeConfig(const RuntimeConfig& other) : impl(nullptr), owned(false) {
    if (other.impl) {
        impl = rc_new_impl(*other.impl);
        owned = true;
    }
}

RuntimeConfig::RuntimeConfig(RuntimeConfig&& other) noexcept : impl(other.impl), owned(other.owned) {
    // a view stays in place: this is a view of the same storage
    if (owned) {
        other.impl = nullptr;
        other.owned = false;
    }
}

RuntimeConfig& RuntimeConfig::operator=(const RuntimeConfig& other) {
    if (this == &other) {
        return *this;
    }
    if (impl && !owned) {
        rc_assign_view_state(*impl, other.impl);
        return *this;
    }
    if (!other.impl) {
        if (owned) {
            delete impl;
        }
        impl = nullptr;
        owned = false;
        return *this;
    }
    // an owner's state is assigned in place, which cannot fail; only a RuntimeConfig without state allocates, and a
    // failed allocation leaves it unchanged (PR #5578: the state used to be released before the allocation)
    if (impl) {
        *impl = *other.impl;
        return *this;
    }
    impl = rc_new_impl(*other.impl);
    owned = true;
    return *this;
}

RuntimeConfig& RuntimeConfig::operator=(RuntimeConfig&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    if (impl && !owned) {
        rc_assign_view_state(*impl, other.impl);
        // the state moved from an owner is released, so that it has no state, as after any other move
        if (other.owned) {
            delete other.impl;
            other.impl = nullptr;
            other.owned = false;
        }
        return *this;
    }
    if (owned) {
        delete impl;
    }
    impl = other.impl;
    owned = other.owned;
    // a view stays in place: this is a view of the same storage
    if (owned) {
        other.impl = nullptr;
        other.owned = false;
    }
    return *this;
}

RuntimeConfig::~RuntimeConfig() {
    if (owned && impl) {
        delete impl;
    }
}

RuntimeConfig::Impl& RuntimeConfig::implRef() {
    if (!impl) {
        impl = new Impl();
        owned = true;
    }
    return *impl;
}

const RuntimeConfig::Impl& RuntimeConfig::implRef() const {
    if (!impl) {
        static const Impl empty;
        return empty;
    }
    return *impl;
}

QoreProgram* RuntimeConfig::getProgram() const {
    return implRef().pgm;
}

void RuntimeConfig::setProgram(QoreProgram* pgm) {
    implRef().pgm = pgm;
}

const QoreProgramLocation* RuntimeConfig::getLocation() const {
    return implRef().loc;
}

void RuntimeConfig::setLocation(const QoreProgramLocation* loc) {
    implRef().loc = loc;
}

const AbstractStatement* RuntimeConfig::getStatement() const {
    return implRef().stmt;
}

void RuntimeConfig::setStatement(const AbstractStatement* stmt) {
    implRef().stmt = stmt;
}

QoreParseOptions RuntimeConfig::getParseOptions() const {
    return implRef().po;
}

void RuntimeConfig::setParseOptions(const QoreParseOptions& po) {
    implRef().po = po;
}

ThreadLocalProgramData* RuntimeConfig::getThreadLocalProgramData() const {
    return implRef().tlpd;
}

void RuntimeConfig::setThreadLocalProgramData(ThreadLocalProgramData* tlpd) {
    implRef().tlpd = tlpd;
}

QoreObject* RuntimeConfig::getObject() const {
    return implRef().obj;
}

void RuntimeConfig::setObject(QoreObject* obj) {
    implRef().obj = obj;
}

const qore_class_private* RuntimeConfig::getClass() const {
    return implRef().cls;
}

void RuntimeConfig::setClass(const qore_class_private* cls) {
    implRef().cls = cls;
}

const QoreStackLocation* RuntimeConfig::getStackLocation() const {
    return implRef().stack_loc;
}

void RuntimeConfig::setStackLocation(const QoreStackLocation* stack_loc) {
    implRef().stack_loc = stack_loc;
}

const QoreTypeInfo* RuntimeConfig::getReturnTypeInfo() const {
    return implRef().return_type_info;
}

void RuntimeConfig::setReturnTypeInfo(const QoreTypeInfo* return_type_info) {
    implRef().return_type_info = return_type_info;
}

// Public flags occupy the low bits; adding a flag must keep this projection disjoint.
static_assert(((QCF_NOOP | QCF_USES_EXTRA_ARGS | QCF_CONSTANT_INTERN | QCF_DEPRECATED | QCF_RET_VALUE_ONLY
    | QCF_RUNTIME_NOOP | QCF_ABSTRACT_OVERRIDE_ALL | QCF_NAMED_ARGS | QCF_NO_SIDE_EFFECTS | QCF_DETERMINISTIC
    | QCF_NO_DOMAIN_THROW | QCF_HOST_PORTABLE | QCF_OWN_PROGRAM_STATE | QCF_CURRENT_THREAD_ONLY | QCF_MODULE_OWNED
    | QCF_NO_PARTIAL_ARGS | QCF_CONDITIONAL_ACCESS)
    & LexicalSemanticPolicy::NativeMask) == 0);

q_rt_flags_t RuntimeConfig::getRuntimeFlags() const {
    return implRef().rtflags & ~LexicalSemanticPolicy::NativeMask;
}

void RuntimeConfig::setRuntimeFlags(q_rt_flags_t flags) {
    auto& state = implRef().rtflags;
    state = (state & LexicalSemanticPolicy::NativeMask) | (flags & ~LexicalSemanticPolicy::NativeMask);
}

q_rt_flags_t QoreRuntimeFlags::get(const RuntimeConfig& rc) {
    return rc.implRef().rtflags;
}

void QoreRuntimeFlags::set(RuntimeConfig& rc, q_rt_flags_t flags) {
    rc.implRef().rtflags = flags;
}

LexicalSemanticPolicy qore_get_native_semantic_policy() {
    return LexicalSemanticPolicy::fromNativeFlags(QoreRuntimeFlags::get(rc_get_tls_ref()));
}

int RuntimeConfig::getElement() const {
    return implRef().element;
}

void RuntimeConfig::setElement(int element) {
    implRef().element = element;
}

const QoreClosureBase* RuntimeConfig::getClosureEnv() const {
    return implRef().closure_env;
}

void RuntimeConfig::setClosureEnv(const QoreClosureBase* closure_env) {
    implRef().closure_env = closure_env;
}

bool RuntimeConfig::hasThreadLocalData() const {
    return implRef().hasThreadLocalData();
}

bool RuntimeConfig::isValid() const {
    return implRef().isValid();
}

RuntimeConfig rc_get_current() {
    // Get loc, stmt, po, element from the authoritative TLS RuntimeConfig
    RuntimeConfig& tls_rc = rc_get_tls_ref();
    RuntimeConfig rc;
    rc.setProgram(getProgram());
    rc.setLocation(tls_rc.getLocation());
    rc.setStatement(tls_rc.getStatement());
    rc.setParseOptions(tls_rc.getParseOptions());
    QoreRuntimeFlags::set(rc, QoreRuntimeFlags::get(tls_rc));
    rc.setElement(tls_rc.getElement());  // element is now stored in tl_runtime_config
    rc.setThreadLocalProgramData(get_thread_local_program_data());
    QoreObject* obj = nullptr;
    const qore_class_private* cls = nullptr;
    runtime_get_object_and_class(obj, cls);
    rc.setObject(obj);
    rc.setClass(cls);
    rc.setStackLocation(get_runtime_stack_location());
    rc.setReturnTypeInfo(getReturnTypeInfo());
    // closure_env is not directly accessible via getter - leave as nullptr
    return rc;
}

RuntimeConfig rc_get_parse_time() {
    RuntimeConfig rc;
    // For parse-time, we only need the program for parse options access
    // Other fields are left as defaults (nullptr/0)
    rc.setProgram(getProgram());
    rc.setParseOptions(rc_get_tls_ref().getParseOptions());
    QoreRuntimeFlags::set(rc, QoreRuntimeFlags::get(rc_get_tls_ref()));
    // tlpd may be available during parsing, but we don't require it
    rc.setThreadLocalProgramData(get_thread_local_program_data());
    return rc;
}

// Get a reference to the TLS RuntimeConfig for direct updates
// Ensures loc is initialized to &loc_builtin if not yet set
// the data of the thread-local RuntimeConfig (see rc_get_tls_ref()); constant-initialized
static thread_local RuntimeConfig::Impl tl_runtime_config_impl;

RuntimeConfig& rc_get_tls_ref() {
    // Thread-local RuntimeConfig - the authoritative source for runtime context
    // Updated by RuntimeConfigLocationHelper and other helpers
    static thread_local RuntimeConfig tl_runtime_config(&tl_runtime_config_impl, false);
    if (!tl_runtime_config.getLocation()) {
        tl_runtime_config.setLocation(&loc_builtin);
    }
    return tl_runtime_config;
}

void rc_tls_set_call_site_ptr(const QoreProgramLocation** call_site_ptr) {
    rc_get_tls_ref().implRef().call_site_ptr = call_site_ptr;
}

// documented in RuntimeConfig.h
int rc_tls_swap_element(int element) {
    RuntimeConfig::Impl& impl = tl_runtime_config_impl;
    int old = impl.element;
    impl.element = element;
    return old;
}

RuntimeConfig::Impl* rc_get_tls_impl() {
    // the thread's RuntimeConfig is set up first
    rc_get_tls_ref();
    return &tl_runtime_config_impl;
}

RuntimeConfig& rc_get_current_ref() {
    // Update fields not managed by helpers from TLS
    RuntimeConfig& tls_rc = rc_get_tls_ref();
    // the thread's data is looked up once for all the fields (qore#7336)
    if (!rc_set_current_from_thread(tls_rc)) {
        // Shutdown or non-Qore threads: thread data is unavailable
        tls_rc.setProgram(nullptr);
        tls_rc.setThreadLocalProgramData(nullptr);
        tls_rc.setObject(nullptr);
        tls_rc.setClass(nullptr);
        tls_rc.setStackLocation(nullptr);
        tls_rc.setReturnTypeInfo(nullptr);
        return tls_rc;
    }
    // closure_env is not directly accessible via getter - leave as nullptr
    // loc, stmt, po, element are managed by helpers - don't overwrite
    return tls_rc;
}

void rc_sync_to_thread(const RuntimeConfig& rc) {
    // Update runtime location/statement if changed
    update_runtime_statement_location(rc.getStatement(), rc.getLocation(), rc.getParseOptions());
    QoreRuntimeFlags::set(rc_get_tls_ref(), QoreRuntimeFlags::get(rc));
    // Note: Other fields (pgm, tlpd, obj, cls) are typically managed via
    // RAII helpers like ProgramThreadCountContextHelper and ObjectSubstitutionHelper
    // and should not be modified directly here to avoid breaking invariants.
}

RuntimeConfigHelper::RuntimeConfigHelper() : config(rc_get_current()), needs_sync(false) {
}

RuntimeConfigHelper::~RuntimeConfigHelper() {
    if (needs_sync) {
        rc_sync_to_thread(config);
    }
}

//! sets the statement and the location of the current thread, with the parse options of \a rc
/** Out of line: the options are a temporary passed by reference, and a caller that takes the address of a local gets
    the stack protector's check; RuntimeConfigLocationHelper, which calls this only when it is given no exception sink
    or no parse options, runs on every AST statement
*/
static __attribute__((noinline, cold)) void rc_update_thread_location(const AbstractStatement* stmt,
        const QoreProgramLocation* loc, const RuntimeConfig& rc) {
    update_runtime_statement_location(stmt, loc, rc.getParseOptions());
}

RuntimeConfigLocationHelper::RuntimeConfigLocationHelper(RuntimeConfig& rc,
        const QoreProgramLocation* new_loc,
        const AbstractStatement* new_stmt,
        bool has_po,
        const QoreParseOptions& new_po,
        ExceptionSink* xsink)
    : rc(rc), old_loc(rc.getLocation()), old_stmt(rc.getStatement()), old_po(rc.getParseOptions()),
      tls_old_loc(rc.getLocation()), tls_old_stmt(rc.getStatement()), tls_old_po(rc.getParseOptions()),
      restore_po(has_po), used_swap(false) {
    rc.setLocation(new_loc);
    if (new_stmt) {
        rc.setStatement(new_stmt);
    }
    if (has_po) {
        rc.setParseOptions(new_po);
    }
    // Sync to TLS so code that falls back to TLS (like rc_get_current() from contexts
    // without RuntimeConfig access) gets the correct location
    if (xsink) {
        used_swap = true;
        swap_runtime_statement_location(xsink, rc.getStatement(), rc.getLocation(), rc.getParseOptions(),
            tls_old_stmt, tls_old_loc, tls_old_po);
    } else {
        rc_update_thread_location(rc.getStatement(), rc.getLocation(), rc);
    }
}

RuntimeConfigLocationHelper::~RuntimeConfigLocationHelper() {
    rc.setLocation(old_loc);
    rc.setStatement(old_stmt);
    if (restore_po) {
        rc.setParseOptions(old_po);
    }
    // Restore TLS to old values
    if (restore_po) {
        update_runtime_statement_location(tls_old_stmt, tls_old_loc, tls_old_po);
    } else if (used_swap) {
        update_runtime_statement_location(tls_old_stmt, tls_old_loc);
    } else {
        rc_update_thread_location(old_stmt, old_loc, rc);
    }
}

RuntimeConfigObjectHelper::RuntimeConfigObjectHelper(RuntimeConfig& rc,
        QoreObject* new_obj,
        const qore_class_private* new_cls)
    : rc(rc), old_obj(rc.getObject()), old_cls(rc.getClass()) {
    rc.setObject(new_obj);
    rc.setClass(new_cls);
}

RuntimeConfigObjectHelper::~RuntimeConfigObjectHelper() {
    rc.setObject(old_obj);
    rc.setClass(old_cls);
}

RuntimeConfigClosureHelper::RuntimeConfigClosureHelper(RuntimeConfig& rc,
        const QoreClosureBase* new_closure_env)
    : rc(rc), old_closure_env(rc.getClosureEnv()) {
    rc.setClosureEnv(new_closure_env);
}

RuntimeConfigClosureHelper::~RuntimeConfigClosureHelper() {
    rc.setClosureEnv(old_closure_env);
}

RuntimeConfigElementHelper::RuntimeConfigElementHelper(RuntimeConfig& rc, int new_element)
    : rc(rc), old_element(rc.getElement()) {
    rc.setElement(new_element);
    // Update tl_runtime_config directly - it's the authoritative source for element
    rc_get_tls_ref().setElement(new_element);
}

RuntimeConfigElementHelper::~RuntimeConfigElementHelper() {
    rc.setElement(old_element);
    rc_get_tls_ref().setElement(old_element);
}

RuntimeConfigStackHelper::RuntimeConfigStackHelper(RuntimeConfig& rc, QoreStackLocation* stack_loc)
    : rc(rc), old_stack_loc(rc.getStackLocation()) {
    // Link new stack location to the previous one
    stack_loc->setNext(old_stack_loc);

    // Update RuntimeConfig (fast, no lock needed)
    rc.setStackLocation(stack_loc);

    // Sync to TLS for cross-thread stack access
    update_runtime_stack_location(stack_loc);
}

RuntimeConfigStackHelper::~RuntimeConfigStackHelper() {
    // Restore RuntimeConfig (fast, no lock needed)
    rc.setStackLocation(old_stack_loc);

    // Sync to TLS for cross-thread stack access
    update_runtime_stack_location(old_stack_loc);
}
