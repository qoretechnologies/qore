/*
    ModuleManager.cpp

    Qore module manager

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

#include <tuple>
#include "qore/Qore.h"
#include "qore/intern/QoreNeverDestroyed.h"
// inherit_module_sandbox_manager() derefs a QoreSandboxManager; QoreProgram.h only forward-declares
// it, so this translation unit needs the definition to compile outside a single-compilation-unit
// build
#include "qore/QoreSandboxManager.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/qore_dl_error.h"
#include "qore/intern/QoreModuleIsolation.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/QoreSandboxPollOps.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreDir.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/QoreModuleSourceFingerprints.h"
#include "qore/intern/xxhash.h"
#include "qore/intern/QorePluginRegistry.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/QoreWaitGraph.h"

// dlopen() flags
#define QORE_DLOPEN_FLAGS RTLD_LAZY|RTLD_GLOBAL
#define QORE_DLOPEN_NOW_FLAGS RTLD_NOW|RTLD_GLOBAL

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecCode.h>
#include <Security/SecStaticCode.h>
#endif

#ifdef HAVE_GLOB_H
#include <glob.h>
#else
#include "qore/intern/qore_glob.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <tuple>
#include <functional>
#include <set>
#include <string>
#include <sys/stat.h>
#ifndef _Q_WINDOWS
#include <fcntl.h>
#include <unistd.h>
#endif
#include <sys/types.h>
#include <vector>
#ifndef _Q_WINDOWS
#include <dirent.h>
#endif

// only the current module API is supported: modules built for an earlier one carry the inline code of the headers
// they were built with, which this library does not support (see QORE_MODULE_API_MINOR)
static const qore_mod_api_compat_s qore_mod_api_list_l[] = {
    {QORE_MODULE_API_MAJOR, QORE_MODULE_API_MINOR},
};
#define QORE_MOD_API_LEN (sizeof(qore_mod_api_list_l)/sizeof(struct qore_mod_api_compat_s))

// public symbols
const qore_mod_api_compat_s* qore_mod_api_list = qore_mod_api_list_l;
const unsigned qore_mod_api_list_len = QORE_MOD_API_LEN;

FILE* qore_open_regular_file(const char* path) {
#ifdef _Q_WINDOWS
    return fopen(path, "rb");
#else
    // a file that is not a regular file is not opened at all: opening a FIFO for reading blocks until a writer opens it
    struct stat sb;
    if (stat(path, &sb) || !S_ISREG(sb.st_mode)) {
        return nullptr;
    }
    // without blocking, in case the file was replaced by a FIFO since, and then only if it is still a regular file:
    // not necessarily the one stat() saw, as a build replaces a module or a depfile atomically by renaming a new file
    // over it, which must be read like the old one (refusing it would load an out-of-date module without a warning)
    int fd = qore_move_internal_descriptor(open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    if (fd < 0) {
        return nullptr;
    }
    struct stat fsb;
    if (fstat(fd, &fsb) || !S_ISREG(fsb.st_mode)) {
        close(fd);
        return nullptr;
    }
    // reads of a regular file do not block anyway; the flag is cleared so that the stream behaves as fopen()'s
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
        close(fd);
        return nullptr;
    }
    FILE* fp = fdopen(fd, "rb");
    if (!fp) {
        close(fd);
    }
    return fp;
#endif
}

const pthread_mutexattr_t* qore_module_manager_mutex_attr() {
#ifdef DEBUG
    // made once, before the module manager (a static object) is constructed
    static const pthread_mutexattr_t* attr = []() -> const pthread_mutexattr_t* {
        static pthread_mutexattr_t a;
        if (pthread_mutexattr_init(&a) || pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK)) {
            return nullptr;
        }
        return &a;
    }();
    return attr;
#else
    return nullptr;
#endif
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreModuleManager> QMM_storage;
QoreModuleManager& QMM = QMM_storage.value;

void QoreModuleManager::forkChild(int tid) {
    // the threads that waited for or loaded modules do not exist in the child
    module_load_waiting = 0;
    // their waits in the wait-for graph are dropped by its own fork handler
    for (auto& i : module_load_map) {
        ModuleLoadEntry& e = i.second;
        e.waiters = 0;
        if (e.state == MLS_INITIALIZING && e.owner_tid != tid) {
            e.state = MLS_FAILED;
            // called by a fork handler, which cannot throw: without memory for the message, the load fails with
            // the message it has
            try {
                e.err = "LOAD-MODULE-ERROR";
                e.desc = "the module was being initialized by another thread when the process was forked; it "
                    "cannot be loaded in the child process";
            } catch (...) {
            }
        }
    }
    // leaf locks of the parse option masks, held briefly by their readers and writers in the parent's other threads
    new (&po_mask_lock) std::mutex();
    for (auto& i : map) {
        i.second->reinitParseOptionMaskLockAfterFork();
    }
    qore_condition_ops(module_load_cond).reinitAfterFork();
    mutex.reinitAfterFork(qore_module_manager_mutex_attr());
}

namespace {
//! the fork handler of the module manager (see QoreForkHandlers.h)
class QoreModuleManagerForkHandler : public QoreForkHandler {
public:
    QoreModuleManagerForkHandler() : QoreForkHandler(QFLR_MODULE_MANAGER, "module_manager") {
    }

    void prepare() noexcept override {
    }

    void parent() noexcept override {
    }

    void child() noexcept override {
        QMM.forkChild(qore_fork_get_tid());
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<QoreModuleManagerForkHandler> qmm_fork_handler;
}
ModuleManager MM;

// thread-local counter tracking nested module loading depth
// when > 0, parseLoadModule should not try to acquire the mutex
static thread_local int module_load_depth = 0;

// thread-local memoization of failed module loads during an active parse or module-load tree (qore#8988)
// Prevents O(b^d) exponential re-parsing when a missing binary module or broken leaf is required through
// many paths in a deep module DAG.  Cleared when the outermost parse/load scope ends, whenever global module
// search paths change, or when a new module is registered on ANY thread (via a global atomic generation).
namespace {
struct ModuleLoadFailKey {
    std::string spec;
    std::string script_dir;
    mod_op_e op = MOD_OP_NONE;
    std::vector<int> version;
    QoreParseOptions po_restrictions;
    QoreParseOptions dep_restrictions;
    // the mask of the masked module load in progress in the thread, if any (qore#9943)
    bool has_po_mask = false;
    QoreParseOptions mask_strip;
    QoreParseOptions mask_add;
    int64 aot_relief_dom = 0;
    unsigned load_opt = 0;
    int warning_mask = 0;
    // The same warning mask can deliver warnings to a separate sink or fail the parse (qore#9943).
    bool warnings_as_errors = false;
    bool has_target_pgm = false;
    bool msg_restricted = false;
    bool target_sandboxed = false;
    uint64_t own_sm_id = 0;
    uint64_t creator_sm_id = 0;
    bool caller_sandboxed = false;
    qore_program_id_t caller_sb_pgm_id = 0;
    uint64_t caller_sm_id = 0;
    uint64_t caller_policy_sm_id = 0;
    uint64_t lift_sm_id = 0;
    bool caller_po_unresolved = false;
    QoreParseOptions caller_po_restrictions;
    QoreParseOptions caller_po_positive;
    bool caller_untrusted = false;
    //! true if the messages of the load are those for sandboxed code (module_msg_hides_other_loads(), qore#9004)
    bool msg_limited = false;
    bool caller_may_load_native = true;
    int target_exec_mode = -1;
    bool target_library_module = false;
    std::vector<std::string> prepended_paths;
    std::vector<std::string> appended_paths;
    std::vector<std::tuple<char, std::string, uint64_t>> reexport_imports;

    bool operator<(const ModuleLoadFailKey& o) const {
        return std::tie(spec, script_dir, op, version, po_restrictions, dep_restrictions, has_po_mask, mask_strip,
            mask_add, aot_relief_dom, load_opt, warning_mask, warnings_as_errors, has_target_pgm,
            msg_restricted, target_sandboxed, own_sm_id, creator_sm_id,
            caller_sandboxed, caller_sb_pgm_id, caller_sm_id, caller_policy_sm_id, lift_sm_id,
            caller_po_unresolved, caller_po_restrictions, caller_po_positive, caller_untrusted, msg_limited,
            caller_may_load_native, target_exec_mode, target_library_module, prepended_paths, appended_paths,
            reexport_imports)
            < std::tie(o.spec, o.script_dir, o.op, o.version, o.po_restrictions, o.dep_restrictions,
                o.has_po_mask, o.mask_strip, o.mask_add, o.aot_relief_dom, o.load_opt, o.warning_mask, o.warnings_as_errors,
                o.has_target_pgm, o.msg_restricted,
                o.target_sandboxed, o.own_sm_id, o.creator_sm_id, o.caller_sandboxed, o.caller_sb_pgm_id,
                o.caller_sm_id, o.caller_policy_sm_id, o.lift_sm_id, o.caller_po_unresolved,
                o.caller_po_restrictions, o.caller_po_positive, o.caller_untrusted, o.msg_limited,
                o.caller_may_load_native,
                o.target_exec_mode, o.target_library_module, o.prepended_paths, o.appended_paths,
                o.reexport_imports);
    }
};

struct ModuleLoadFailEntry {
    QoreException* ex_chain = nullptr;
    bool err_sandboxed = false;
    qore_program_id_t err_pgm_id = 0;
    bool was_not_found = false;
    bool replayed = false;

    ModuleLoadFailEntry() = default;
    ModuleLoadFailEntry(const ModuleLoadFailEntry&) = delete;
    ModuleLoadFailEntry& operator=(const ModuleLoadFailEntry&) = delete;

    ModuleLoadFailEntry(ModuleLoadFailEntry&& o) noexcept
            : ex_chain(o.ex_chain), err_sandboxed(o.err_sandboxed), err_pgm_id(o.err_pgm_id),
              was_not_found(o.was_not_found), replayed(o.replayed) {
        o.ex_chain = nullptr;
    }

    ModuleLoadFailEntry& operator=(ModuleLoadFailEntry&& o) noexcept {
        if (this != &o) {
            clear();
            ex_chain = o.ex_chain;
            err_sandboxed = o.err_sandboxed;
            err_pgm_id = o.err_pgm_id;
            was_not_found = o.was_not_found;
            replayed = o.replayed;
            o.ex_chain = nullptr;
        }
        return *this;
    }

    ~ModuleLoadFailEntry() {
        clear();
    }

    void clear() noexcept {
        if (ex_chain) {
            // Non-allocating release (qore#8988 fu3 S3): cached chains contain only non-CT_USER allowlisted
            // system/parse exceptions whose err/desc/arg/callStack hold no user-object destructors.
            ex_chain->del(nullptr);
            ex_chain = nullptr;
        }
    }
};

// Global generation counter bumped on module registration and global module-dir changes so all threads'
// active caches invalidate immediately (qore#8988 fu1 S2) without touching destroyed TLS at process exit (S6).
static std::atomic<uint64_t> module_load_fail_cache_gen{0};

struct ModuleLoadFailCacheHolder;
static constinit thread_local ModuleLoadFailCacheHolder* module_load_fail_cache_ptr = nullptr;
static constinit thread_local int module_load_fail_cache_depth = 0;
static constinit thread_local bool module_load_last_init_failed = false;
static constinit thread_local bool module_load_last_other_thread_failed = false;
static constinit thread_local bool module_load_last_policy_refused = false;
static constinit thread_local bool module_load_user_code_ran = false;

//! RAII saver/propagator for the four per-frame module-load thread-local flags (qore#8988 fu5 S5)
struct ModuleLoadFlagsGuard {
    bool prev_init_failed;
    bool prev_other_thread_failed;
    bool prev_policy_refused;
    bool prev_user_code_ran;
    bool committed = false;

    ModuleLoadFlagsGuard() noexcept
            : prev_init_failed(module_load_last_init_failed),
              prev_other_thread_failed(module_load_last_other_thread_failed),
              prev_policy_refused(module_load_last_policy_refused),
              prev_user_code_ran(module_load_user_code_ran) {
        module_load_last_init_failed = false;
        module_load_last_other_thread_failed = false;
        module_load_last_policy_refused = false;
        module_load_user_code_ran = false;
    }

    void finish(bool failed, bool& this_init_failed, bool& this_other_thread_failed,
            bool& this_policy_refused, bool& this_user_code_ran) noexcept {
        this_init_failed = module_load_last_init_failed;
        this_other_thread_failed = module_load_last_other_thread_failed;
        this_policy_refused = module_load_last_policy_refused;
        this_user_code_ran = module_load_user_code_ran;
        module_load_last_init_failed = prev_init_failed;
        // Propagate other-thread MLS_FAILED, policy/sandbox refusals, and user-code-raised failures to an
        // enclosing load that failed as a consequence (qore#8988 fu2 B1', fu3 S2, fu4 B3, fu5 S5)
        module_load_last_other_thread_failed = prev_other_thread_failed || (failed && this_other_thread_failed);
        module_load_last_policy_refused = prev_policy_refused || (failed && this_policy_refused);
        module_load_user_code_ran = prev_user_code_ran || (failed && this_user_code_ran);
        committed = true;
    }

    ~ModuleLoadFlagsGuard() noexcept {
        if (!committed) {
            module_load_last_init_failed = prev_init_failed;
            module_load_last_other_thread_failed = prev_other_thread_failed || module_load_last_other_thread_failed;
            module_load_last_policy_refused = prev_policy_refused || module_load_last_policy_refused;
            module_load_user_code_ran = prev_user_code_ran || module_load_user_code_ran;
        }
    }

    ModuleLoadFlagsGuard(const ModuleLoadFlagsGuard&) = delete;
    ModuleLoadFlagsGuard& operator=(const ModuleLoadFlagsGuard&) = delete;
};

struct ModuleLoadFailCacheHolder {
    uint64_t seen_gen = 0;
    std::map<ModuleLoadFailKey, ModuleLoadFailEntry> entries;

    ModuleLoadFailCacheHolder() {
        module_load_fail_cache_ptr = this;
    }

    ~ModuleLoadFailCacheHolder() {
        entries.clear();
        module_load_fail_cache_ptr = nullptr;
    }

    void syncGen() {
        uint64_t cur = module_load_fail_cache_gen.load(std::memory_order_acquire);
        if (seen_gen != cur) {
            entries.clear();
            seen_gen = cur;
        }
    }
};

static ModuleLoadFailCacheHolder* get_module_load_fail_cache() {
    static thread_local ModuleLoadFailCacheHolder holder;
    return module_load_fail_cache_ptr;
}

static bool is_plain_exception_value(const QoreValue& arg) {
    qore_type_t t = arg.getType();
    return t == NT_NOTHING || t == NT_STRING || t == NT_INT || t == NT_FLOAT || t == NT_BOOLEAN;
}

static bool is_cacheable_module_load_error(const ExceptionSink& xsink) {
    // Stack and memory exhaustion depend on the caller, even when reported by the parser.
    if (qore_has_thread_stack_error(xsink)) {
        return false;
    }
    const QoreException* head = qore_es_private::get(xsink)->head;
    if (!head) {
        return false;
    }
    // Walk the entire exception chain so any user-thrown (CT_USER), non-primitive value (which could carry a
    // user destructor), or non-repeatable error anywhere in the chain prevents caching (qore#8988 fu3 B1).
    for (const QoreException* e = head; e; e = e->next) {
        if (e->type == CT_USER) {
            return false;
        }
        if (e->err.getType() != NT_STRING) {
            return false;
        }
        qore_type_t dt = e->desc.getType();
        if (dt != NT_STRING && dt != NT_NOTHING) {
            return false;
        }
        if (!is_plain_exception_value(e->arg)) {
            return false;
        }
        QoreStringValueHelper err_str(e->err);
        // An import into the target Program depends on its existing symbols. Otherwise accept the parser's
        // own diagnostics regardless of code, including warnings raised as errors. Keep the existing fallback
        // for errors raised directly on an ExceptionSink by the loader and parser (qore#8988, qore#9943).
        const char* err = err_str->c_str();
        if (!err || !*err || !strcmp(err, "MODULE-LOAD-ERROR")) {
            return false;
        }
        if (!e->parser_origin && strcmp(err, "LOAD-MODULE-ERROR") && strcmp(err, "PARSE-EXCEPTION")
                && strcmp(err, "PARSE-TYPE-ERROR") && strcmp(err, "PARSE-ERROR")
                && strcmp(err, "MODULE-PARSE-OPTION-MASK-ERROR")) {
            return false;
        }
    }
    return true;
}

#ifdef DEBUG
static QoreNeverDestroyed<std::mutex> dbg_mod_attempts_mtx_storage;
static QoreNeverDestroyed<std::unordered_map<std::string, int64>> dbg_mod_attempts_storage;
#endif
} // anonymous namespace

void qore_module_load_mark_user_code_ran() {
    module_load_user_code_ran = true;
}

#ifdef DEBUG
void qore_dbg_reset_module_load_attempts() {
    std::lock_guard<std::mutex> lock(dbg_mod_attempts_mtx_storage.value);
    dbg_mod_attempts_storage.value.clear();
}

int64 qore_dbg_get_module_load_attempts(const char* name) {
    if (!name) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(dbg_mod_attempts_mtx_storage.value);
    auto it = dbg_mod_attempts_storage.value.find(name);
    return it == dbg_mod_attempts_storage.value.end() ? 0 : it->second;
}
#endif

QoreModuleLoadFailCacheScope::QoreModuleLoadFailCacheScope() {
    ++module_load_fail_cache_depth;
}

QoreModuleLoadFailCacheScope::~QoreModuleLoadFailCacheScope() {
    assert(module_load_fail_cache_depth > 0);
    if (--module_load_fail_cache_depth == 0) {
        if (module_load_fail_cache_ptr) {
            module_load_fail_cache_ptr->entries.clear();
        }
    }
}

void qore_clear_module_load_fail_cache() {
    module_load_fail_cache_gen.fetch_add(1, std::memory_order_release);
}

static QoreParseOptions get_inherited_module_parse_options(const QoreParseOptions& parent_po,
        const QoreParseOptions& exclude = QoreParseOptions());

static void get_module_load_fail_thread_modifiers(const QoreProgram* ctx_pgm,
        QoreParseOptions& dep_restrictions, int64& relief_dom, const QoreModuleParseOptionMask*& po_mask);

// parent modules queued for %try-child-module attachment when the outermost module load in this thread
// completes; see design/qore-module-structure.md "Child Modules"
static thread_local std::vector<std::string> child_attach_queue;

// modules whose children are currently being attached in this thread; prevents unbounded recursion when
// modules declare each other as children
static thread_local std::set<std::string> child_attach_set;

static bool show_errors = false;

// for detecting recursive user module dependencies
typedef std::set<const char*, ltstr> mod_set_t;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<mod_set_t> modset_storage;
static mod_set_t& modset = modset_storage.value;

// never destroyed: code run at exit can use it (qore#8518)
static QoreNeverDestroyed<QoreModuleDefContext::strset_t> QoreModuleDefContext_vset_storage;
QoreModuleDefContext::strset_t& QoreModuleDefContext::vset = QoreModuleDefContext_vset_storage.value;

static int module_load_check(const char* path) {
    mod_set_t::iterator i = modset.lower_bound(path);
    if (i != modset.end() && !strcmp(*i, path))
        return -1;
    modset.insert(i, path);
    return 0;
}

static void module_load_clear(const char* path) {
    mod_set_t::iterator i = modset.find(path);
    assert(i != modset.end());
    modset.erase(i);
}

static bool has_separated_module_main(const char* path, const char* feature) {
    QoreString modulePath(path);
    modulePath += QORE_DIR_SEP_STR;
    modulePath += feature;
    modulePath += ".qm";

    struct stat sb;
    return !stat(modulePath.c_str(), &sb) && S_ISREG(sb.st_mode);
}

static bool qore_binary_load_error_can_fallback_to_source(ExceptionSink& xsink) {
    if (!xsink.isException()) {
        return false;
    }

    // a binary module that could not be loaded within the stack of this thread is not one to replace with its source,
    // whose parse needs more stack (issue #6047)
    if (qore_has_thread_stack_error(xsink)) {
        return false;
    }

    // Do not fall back to loading the source module when user code already ran and failed (e.g. a dependency's
    // constant/var initializer threw, was interrupted/cancelled, or hit a limit), or when module init failed: falling
    // back would swallow the real error and re-run user code (qore#9747).  A refusal of the load itself is no reason:
    // no user code ran, code that may not load native code gets the source of the module instead (qore#6776; see
    // loadBinaryModuleFromPathIntern()), and the load of the source makes the policy checks again.
    if (module_load_user_code_ran || module_load_last_init_failed) {
        return false;
    }

    QoreValue desc = xsink.getExceptionDesc();
    if (desc.getType() == NT_STRING) {
        QoreStringValueHelper str(desc);
        if (str->c_str() && strstr(str->c_str(), "source fallback is disabled")) {
            return false;
        }
    }

    return true;
}

//! A module load in progress in this thread that can receive the warnings of the module loader
/** There are two kinds of frames: a module load made by a \c %%requires or \c %%try-module directive, which has no
    warning sink of its own, so the parse action that has the directive reports its warnings (\a pgm is the Program
    being parsed), and a module load made at run time by an API (\a pgm is nullptr), which has the warning mask and
    the warning sink, if any, of its caller.  The frames of nested module loads are linked from the innermost one: a
    module loaded from its source parses its own \c %%requires directives while the load of the module is in progress.

    See qore_report_module_load_warning()
*/
struct QoreModuleLoadWarningFrame {
    //! the Program whose parse action has the directive, or nullptr for a module load made at run time
    QoreProgram* pgm;
    //! the location of the directive, if known
    const QoreProgramLocation* loc;
    //! the warning sink of the caller of a module load made at run time, if separate from its exception sink
    ExceptionSink* wsink;
    //! the warning mask of a module load made at run time
    int warning_mask;
    //! the frame of the module load in progress when this one started, if any
    QoreModuleLoadWarningFrame* parent;
    //! the modules loaded from their source in this load because a module that their AOT module was compiled
    //! against is missing: missing module -> the modules loaded from their source (qore#7004)
    /** Reported in one warning when the load ends; see qore_warn_binary_module_source_fallback()
    */
    std::map<std::string, std::set<std::string>> missing_fallbacks = {};
};

static void qore_report_missing_module_fallbacks(QoreModuleLoadWarningFrame& frame);

//! The innermost module load in progress in this thread that can receive the warnings of the module loader, if any
static thread_local QoreModuleLoadWarningFrame* qore_module_load_warning_frame = nullptr;

//! The Program whose parse directive (\c %requires, \c %try-module) the innermost module load of this thread through
//! QoreModuleManager::parseLoadModule() is for, or nullptr for another load (qore#7908)
static thread_local const QoreProgram* qore_directive_load_pgm = nullptr;

//! Sets the Program whose parse directive the module load of this thread is for, for the duration of its scope
class QoreDirectiveLoadHelper {
public:
    //! \a pgm is the Program whose parse directive the load is for, or nullptr for another load
    DLLLOCAL QoreDirectiveLoadHelper(const QoreProgram* pgm) : previous(qore_directive_load_pgm) {
        qore_directive_load_pgm = pgm;
    }

    DLLLOCAL ~QoreDirectiveLoadHelper() {
        qore_directive_load_pgm = previous;
    }

    QoreDirectiveLoadHelper(const QoreDirectiveLoadHelper&) = delete;
    QoreDirectiveLoadHelper& operator=(const QoreDirectiveLoadHelper&) = delete;

private:
    const QoreProgram* previous;
};

//! returns true if the module path that the module loader loads now is the choice of code that is not trusted: a path
//! that a parse directive of the source of a restricted target Program of a parse or module load in another Program
//! gives, while that Program is current (qore#7908)
/** The directive is the target's own code, whatever code parses it; trusted code that loads a module by its path into
    the target (Program::loadModule()) chose the path itself.  Fails closed (see
    qore_switch_target_is_untrusted_module_loader())
*/
static bool qore_module_path_is_target_directive_choice() {
    return qore_directive_load_pgm && qore_directive_load_pgm == getProgram()
        && qore_switch_target_is_untrusted_module_loader();
}

//! Adds a frame for the warnings of the module loader for the duration of its scope
/** See qore_report_module_load_warning()
*/
class QoreModuleLoadWarningFrameHelper {
public:
    //! A module load made by a parse directive of \a pgm at the given location, if known
    DLLLOCAL QoreModuleLoadWarningFrameHelper(QoreProgram* pgm, const QoreProgramLocation* loc)
            : frame({pgm, loc, nullptr, 0, qore_module_load_warning_frame}) {
        assert(pgm);
        qore_module_load_warning_frame = &frame;
    }

    //! A module load made at run time with the given warning sink (nullptr if none) and warning mask
    DLLLOCAL QoreModuleLoadWarningFrameHelper(ExceptionSink* wsink, int warning_mask)
            : frame({nullptr, nullptr, wsink, warning_mask, qore_module_load_warning_frame}) {
        qore_module_load_warning_frame = &frame;
    }

    DLLLOCAL ~QoreModuleLoadWarningFrameHelper() {
        assert(qore_module_load_warning_frame == &frame);
        // the modules loaded from their source because a module is missing are reported once for the load
        // (qore#7004)
        if (!frame.missing_fallbacks.empty()) {
            qore_report_missing_module_fallbacks(frame);
        }
        qore_module_load_warning_frame = frame.parent;
    }

    QoreModuleLoadWarningFrameHelper(const QoreModuleLoadWarningFrameHelper&) = delete;
    QoreModuleLoadWarningFrameHelper& operator=(const QoreModuleLoadWarningFrameHelper&) = delete;

private:
    QoreModuleLoadWarningFrame frame;
};

//! Raises the parse stack error and returns -1 if a module load in this thread has reached the parse stack reserve
/** Every module load that loads or merges a module comes through loadModuleIntern() (or, for a statically linked AOT
    module, registerAOTStaticModuleIntern()), including the loads of the dependencies of a binary or AOT module
    (loadAOTBinaryModuleDependencies(), the dependencies of a binary module's description) and of child modules,
    which load the modules that they depend on in turn, with no stack check of their own: the load stops while the
    parse stack reserve remains, as the parse of a source module does (issue #6047; see
    QoreModuleManager::parseLoadModule()).  The checks are made after the requests that need no stack (the \c qore
    feature, a feature that the Program already has) and before every path that loads, reloads or merges a module
    (see design/qore-module-structure.md)
*/
static int qore_module_load_check_stack(ExceptionSink& xsink) {
    if (!q_thread_parse_stack_reserve_exceeded()) {
        return 0;
    }
    // the error is located at the directive of the nearest module load in progress made by a parse directive with a
    // location (the directive of the module source that has it, for a module that loads modules in turn), as a parse
    // error is; the run-time location during a parse is that of the code that started the parse.  The search passes
    // directive frames without a location (ModuleManager::parseLoadModule(), called by a binary module or by qcc)
    // and stops at a frame of a load made at run time, which only QoreModuleManager::runTimeLoadModule() pushes: its
    // error has the run-time location where the load was made.  The other loads push no frame (loadProviderModule(),
    // loadModuleForReexport(), and the loads of issueParseCmd(), for a %module-cmd directive, and of
    // issueRuntimeCmd()), so their errors are located at the directive of the enclosing load, if any: for example, a
    // constant initializer that runs while %requires Foo loads Foo and loads a data provider module with
    // loadProviderModule()
    const QoreProgramLocation* loc = nullptr;
    for (const QoreModuleLoadWarningFrame* frame = qore_module_load_warning_frame; frame && frame->pgm;
            frame = frame->parent) {
        if (frame->loc) {
            loc = frame->loc;
            break;
        }
    }
    if (loc) {
        xsink.raiseException(*loc, QORE_PARSE_STACK_ERR, QoreValue(), new QoreStringNode(QORE_PARSE_STACK_DESC));
    } else {
        xsink.raiseException(QORE_PARSE_STACK_ERR, QORE_PARSE_STACK_DESC);
    }
    return -1;
}

//! Reports a warning of the module loader about how a module was loaded
/** These are the loader's own warnings: an AOT module that was not loaded and whose source module was loaded instead
    (\c BINARY-MODULE-SOURCE-FALLBACK), an AOT module loaded without functionality (\c BINARY-MODULE-STALE), and a
    child module declared with \c %%try-child-module that failed to load or was not attached (\c MODULE-CHILD-FAILED,
    \c MODULE-CHILD-SKIPPED), as opposed to the parse warnings in the source of a module.  A warning does not fail the load of the module.

    A module load with a \a warning_mask of 0 issues no warning unless \a always is set.  The warning goes to the
    warning sink of the caller of the module load if the caller has one separate from its exception sink (the
    \c *Warn() variants of the module loading APIs) and \a warning_mask is not 0.  A module load without such a sink
    is part of an outer one (see QoreModuleLoadWarningFrame), which decides, from the innermost
    one outwards:
    - a module load made by a \c %%requires or \c %%try-module directive of a Program reports the warning as a
      warning of the parse action that has the directive, if that parse action has a warning sink separate from its
      exception sink and warnings enabled, so that Program::parse() and the other parse APIs return it like any other
      parse warning; if the parse action has warnings disabled (a warning mask of 0, the default of Program::parse()),
      the warning is not issued;
    - a module load made by a directive in the source of a user module is decided by the next frame, the load of the
      user module: the warning mask of the module's parse action can be the module's own (\c %%modern enables all
      warnings), and its parse warnings can be raised in its exception sink, where they are errors;
    - a module load made at run time by an API reports it in the warning sink of its caller if the caller has one and
      warnings enabled; with a warning mask of 0, the warning is not issued; otherwise no caller can receive it;
    - if no frame can receive the warning, it is written to stderr, unless warnings are disabled.

    With a warning mask of 0, no warnings are issued, as documented for the module loading and parse APIs; this
    includes \c BINARY-MODULE-SOURCE-FALLBACK, since the source module that is loaded instead is the module, and the
    program runs as it does without the AOT module.  A warning with \a always set is issued even then (on stderr if no
    frame can receive it), as the code run is not the code that the caller would expect: an AOT module that is out of
    date with its sources, or that lacks functionality.

    @param xsink the exception sink of the module load
    @param caller_wsink the warning sink of the caller of the module load if separate from \a xsink, otherwise nullptr
    @param warning_mask the warning mask of the module load
    @param always issue the warning even when warnings are disabled
    @param err the warning code
    @param name the name of the module
    @param desc the description of the warning; ownership is taken
*/
static void qore_report_module_load_warning(ExceptionSink& xsink, ExceptionSink* caller_wsink, int warning_mask,
        bool always, const char* err, const char* name, QoreStringNode* desc) {
    SimpleRefHolder<QoreStringNode> desc_holder(desc);
    assert(caller_wsink != &xsink);

    // a module load with warnings disabled issues none, whichever load it is part of (as a module load that checks
    // whether an optional module is available)
    if (!warning_mask && !always) {
        return;
    }

    ExceptionSink* target = nullptr;
    // the parse action that receives the warning, if any
    QoreModuleLoadWarningFrame* parse_frame = nullptr;
    bool issue = warning_mask || always;
    if (caller_wsink) {
        if (warning_mask) {
            target = caller_wsink;
        }
    } else {
        for (QoreModuleLoadWarningFrame* frame = qore_module_load_warning_frame; frame; frame = frame->parent) {
            if (frame->pgm) {
                // a module load made by a parse directive in the source of a user module: the load of the user
                // module decides, as the warning mask of the module's parse action can be the module's own (set by
                // %modern, for example), and its parse warnings can be raised in its exception sink, as errors
                if (frame->pgm->getParseOptions64() & PO_IN_MODULE) {
                    continue;
                }
                // a module load made by a parse directive of a Program
                if (!qore_program_private::getParseWarningMask(*frame->pgm)) {
                    issue = always;
                    break;
                }
                target = qore_program_private::getSeparateParseWarningSink(*frame->pgm);
                if (target) {
                    parse_frame = frame;
                } else {
                    // the parse action raises its warnings in its exception sink, where they are errors
                    issue = true;
                }
                break;
            }
            // a module load made at run time
            if (!frame->warning_mask) {
                issue = always;
            } else if (frame->wsink) {
                target = frame->wsink;
            } else {
                issue = true;
            }
            break;
        }
    }

    if (target) {
        // no allocation may happen between the release() calls; the argument evaluation order is unspecified
        SimpleRefHolder<QoreStringNode> arg(new QoreStringNode(name));
        if (parse_frame && parse_frame->loc) {
            // a warning of the parse action, at the location of the directive
            qore_program_private::raiseModuleLoadWarning(*parse_frame->pgm, *target, *parse_frame->loc, err,
                arg.release(), desc_holder.release());
        } else {
            target->raiseExceptionArg(err, arg.release(), desc_holder.release());
        }
        return;
    }
    if (issue) {
        printe("warning: %s\n", desc_holder->c_str());
    }
}

//! Returns the module whose absence made the binary module \a name fail to load, or an empty string
/** The module is missing if it cannot be found (the \c LOAD-MODULE-ERROR of loadModuleIntern() for a feature that is
    not builtin and that no module provides) or if an AOT module that was compiled against it could not load it (the
    \c MODULE-LOAD-ERROR of the AOT runtime, whose argument is the module; see qore_aot_raise_init_error()).  The
    other errors, which a missing module does not explain, are reported in a warning of their own (qore#7004).

    @param binary_xsink the error of the binary module
    @param name the name of the binary module
    @param init_failed if true, also a module that was found and whose initialization failed is returned: it cannot be
    used either
*/
static std::string qore_binary_load_error_missing_module(ExceptionSink& binary_xsink, const char* name,
        bool init_failed = false) {
    QoreValue arg = binary_xsink.getExceptionArg();
    if (arg.getType() != NT_STRING) {
        return std::string();
    }
    // the argument can be an inline short string, which has no node (issue #7038)
    std::string dep = QoreStringDataHelper(arg).c_str();
    if (dep.empty() || dep == name) {
        return std::string();
    }
    QoreStringValueHelper err(binary_xsink.getExceptionErr());
    QoreStringValueHelper desc(binary_xsink.getExceptionDesc());
    if (!strcmp(err->c_str(), "LOAD-MODULE-ERROR")) {
        std::string prefix = "feature '" + dep + "' is not builtin and no module with this name could be found";
        return strncmp(desc->c_str(), prefix.c_str(), prefix.size()) ? std::string() : dep;
    }
    if (!strcmp(err->c_str(), "MODULE-LOAD-ERROR")) {
        std::string text = "requires module '" + dep + "', which could not be loaded";
        if (strstr(desc->c_str(), text.c_str())) {
            return dep;
        }
        text = "requires module '" + dep + "', whose initialization failed";
        return init_failed && strstr(desc->c_str(), text.c_str()) ? dep : std::string();
    }
    return std::string();
}

//! Returns the frame that reports the warnings of the loader for a module load, or nullptr if there is none
/** The frame is the one that decides where a warning of the module load goes (see qore_report_module_load_warning()):
    \a issue is set to \c false if no warning is to be issued
*/
static QoreModuleLoadWarningFrame* qore_module_load_warning_report_frame(ExceptionSink* caller_wsink,
        int warning_mask, bool& issue) {
    issue = warning_mask;
    if (!issue) {
        return nullptr;
    }
    if (caller_wsink) {
        // the frame of the module load made at run time with this warning sink
        for (QoreModuleLoadWarningFrame* frame = qore_module_load_warning_frame; frame; frame = frame->parent) {
            if (!frame->pgm && frame->wsink == caller_wsink) {
                return frame;
            }
        }
        return nullptr;
    }
    for (QoreModuleLoadWarningFrame* frame = qore_module_load_warning_frame; frame; frame = frame->parent) {
        if (frame->pgm) {
            if (frame->pgm->getParseOptions64() & PO_IN_MODULE) {
                continue;
            }
            if (!qore_program_private::getParseWarningMask(*frame->pgm)) {
                issue = false;
                return nullptr;
            }
            return frame;
        }
        if (!frame->warning_mask) {
            issue = false;
            return nullptr;
        }
        return frame;
    }
    return nullptr;
}

//! Reports the modules loaded from their source in a module load because modules are missing, in one warning
/** Reported where a warning of the module load goes (see qore_report_module_load_warning()), when the load ends; the
    missing modules and the modules loaded from their source are listed in the order of their names (qore#7004)
*/
static void qore_report_missing_module_fallbacks(QoreModuleLoadWarningFrame& frame) {
    size_t count = 0;
    for (const auto& i : frame.missing_fallbacks) {
        count += i.second.size();
    }
    // a copy: the modules are cleared before the warning is raised
    std::string first = *frame.missing_fallbacks.begin()->second.begin();
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("%zu AOT module%s %s loaded from %s source "
        "because %s compiled against %s missing: ", count, count == 1 ? "" : "s", count == 1 ? "was" : "were",
        count == 1 ? "its" : "their", count == 1 ? "the modules that it was" : "modules that they were",
        frame.missing_fallbacks.size() == 1 ? "is" : "are"));
    bool first_dep = true;
    for (const auto& i : frame.missing_fallbacks) {
        desc->sprintf("%s'%s' (", first_dep ? "" : ", ", i.first.c_str());
        first_dep = false;
        bool first_mod = true;
        for (const std::string& mod : i.second) {
            desc->sprintf("%s%s", first_mod ? "" : ", ", mod.c_str());
            first_mod = false;
        }
        desc->concat(')');
    }
    desc->concat("; loading a module from its source is slower than loading its AOT module; install the missing "
        "modules to load the AOT modules");
    frame.missing_fallbacks.clear();

    ExceptionSink* target = nullptr;
    if (frame.pgm) {
        target = qore_program_private::getSeparateParseWarningSink(*frame.pgm);
    } else {
        target = frame.wsink;
    }
    if (!target) {
        printe("warning: %s\n", desc->c_str());
        return;
    }
    // no allocation may happen between the release() calls; the argument evaluation order is unspecified
    SimpleRefHolder<QoreStringNode> arg(new QoreStringNode(first.c_str()));
    if (frame.pgm && frame.loc) {
        qore_program_private::raiseModuleLoadWarning(*frame.pgm, *target, *frame.loc,
            "BINARY-MODULE-SOURCE-FALLBACK", arg.release(), desc.release());
    } else {
        target->raiseExceptionArg("BINARY-MODULE-SOURCE-FALLBACK", arg.release(), desc.release());
    }
}

//! Reports that a binary module failed to load and that its source module was loaded instead
/** See qore_report_module_load_warning(); the warning is not reported with a warning mask of 0.

    A binary module that failed to load because a module that it was compiled against is missing (with no refused
    optional-module variant chained after its exception) is reported with the others of the same module load, in one
    warning when that load ends (qore#7004).  When a variant beside the module was refused, its exception follows in
    \a binary_xsink and both reasons are included in the warning.
*/
static void qore_warn_binary_module_source_fallback(ExceptionSink& xsink, ExceptionSink& wsink, int warning_mask,
        const char* name, const char* binary_path, const char* source_path, ExceptionSink& binary_xsink) {
    ExceptionSink* caller_wsink = &xsink == &wsink ? nullptr : &wsink;
    const QoreException* head = qore_es_private::get(binary_xsink)->head;
    if (!head || !head->next) {
        std::string missing = qore_binary_load_error_missing_module(binary_xsink, name);
        if (!missing.empty()) {
            bool issue;
            QoreModuleLoadWarningFrame* frame = qore_module_load_warning_report_frame(caller_wsink, warning_mask,
                issue);
            if (!issue) {
                return;
            }
            if (frame) {
                frame->missing_fallbacks[missing].insert(name);
                return;
            }
        }
    }

    SimpleRefHolder<QoreStringNode> warn_desc(new QoreStringNodeMaker("binary module '%s' for feature '%s' failed "
        "to load; loading source module '%s' instead", qore_msg_path(binary_path).c_str(), name,
        qore_msg_path(source_path).c_str()));

    bool first = true;
    for (const QoreException* e = head; e; e = e->next) {
        QoreStringValueHelper err(e->err);
        QoreStringValueHelper desc(e->desc);
        const char* err_str = err->c_str();
        const char* desc_str = desc->c_str();
        const char* sep = first ? ": " : "; ";
        if (err_str && *err_str) {
            warn_desc->sprintf("%s%s", sep, err_str);
            if (desc_str && *desc_str) {
                warn_desc->sprintf(": %s", desc_str);
            }
            first = false;
        } else if (desc_str && *desc_str) {
            warn_desc->sprintf("%s%s", sep, desc_str);
            first = false;
        }
    }

    qore_report_module_load_warning(xsink, caller_wsink, warning_mask, false, "BINARY-MODULE-SOURCE-FALLBACK", name,
        warn_desc.release());
}

//! Reports the failure of the source module loaded instead of a binary module that failed to load
/** The exception of the binary module, which tells why it was not loaded, follows the exception of the source module
    in \a xsink (as \c next in the exception hash), so that the caller sees both why the binary module was not used and
    why the source module failed.

    @param xsink the exception sink of the module load, with the exception of the source module, if any
    @param name the name of the module
    @param binary_path the path of the binary module
    @param source_path the path of the source module
    @param binary_xsink the exception of the binary module; it is moved to \a xsink
*/
static void qore_raise_binary_module_source_fallback_error(ExceptionSink& xsink, const char* name,
        const char* binary_path, const char* source_path, ExceptionSink& binary_xsink) {
    if (!xsink) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s' from source '%s' after binary "
            "module '%s' failed", name, qore_msg_path(source_path).c_str(), qore_msg_path(binary_path).c_str());
    }
    binary_xsink.appendLastDescription(" (the binary module was not loaded; source module '%s' was tried "
        "instead)", qore_msg_path(source_path).c_str());
    xsink.assimilate(binary_xsink);
}

#ifndef _Q_WINDOWS
//! Returns the modification time of a file in nanoseconds
static int64 qore_module_stat_mtime_ns(const struct stat& sb) {
    long nsec = 0;
#ifdef HAVE_STRUCT_STAT_ST_TIM
    nsec = sb.st_mtim.tv_nsec;
#elif defined(HAVE_STRUCT_STAT_ST_TIMESPEC)
    nsec = sb.st_mtimespec.tv_nsec;
#endif
    return static_cast<int64>(sb.st_mtime) * 1000000000LL + nsec;
}

//! Returns true if the file exists and was modified after \a mtime_ns
static bool qore_module_file_newer(const std::string& path, int64 mtime_ns) {
    struct stat sb;
    return !stat(path.c_str(), &sb) && S_ISREG(sb.st_mode) && qore_module_stat_mtime_ns(sb) > mtime_ns;
}

//! the content hashes of the sources of linked AOT modules computed by this process, by path, size and modification
//! time, so that a source that many modules depend on is hashed once
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> qore_aot_source_hash_mutex_storage;
static std::mutex& qore_aot_source_hash_mutex = qore_aot_source_hash_mutex_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
typedef std::map<std::tuple<std::string, uint64_t, uint64_t>, uint64_t> qore_aot_source_hash_map_t;
static QoreNeverDestroyed<qore_aot_source_hash_map_t> qore_aot_source_hashes_storage;
static qore_aot_source_hash_map_t& qore_aot_source_hashes = qore_aot_source_hashes_storage.value;
static QoreNeverDestroyed<QoreForkStdMutex> qore_aot_source_hash_fork_handler(qore_aot_source_hash_mutex, QFLR_LEAF,
    "aot_module_source_hashes");

//! Returns the content hash of a file whose size and modification time are given, from the cache or computed
static bool qore_module_source_hash(const std::string& path, const QoreAOTSourceStatFingerprint& st, uint64_t& hash,
        ExceptionSink& xsink) {
    std::tuple<std::string, uint64_t, uint64_t> key(path, st.size, st.mtime_ns);
    {
        std::lock_guard<std::mutex> lck(qore_aot_source_hash_mutex);
        auto i = qore_aot_source_hashes.find(key);
        if (i != qore_aot_source_hashes.end()) {
            hash = i->second;
            return true;
        }
    }
    // the file is hashed without the lock
    if (!qore_aot_file_content_hash(path.c_str(), hash, &xsink)) {
        return false;
    }
    // a file that changed while it was hashed is not cached
    QoreAOTSourceStatFingerprint after;
    if (getAOTSourceStatFingerprint(path.c_str(), after) && after.size == st.size && after.mtime_ns == st.mtime_ns) {
        std::lock_guard<std::mutex> lck(qore_aot_source_hash_mutex);
        qore_aot_source_hashes.emplace(std::move(key), hash);
    }
    return true;
}

//! Returns true if a source of a linked AOT module has changed since the module was compiled
/** The size and modification time that qcc recorded for the source decide first: if both are unchanged, the source
    is unchanged, and it is not read.  A source with another size has changed.  A source with the same size and
    another modification time, as after a checkout, an artifact copy or a package extraction, has changed only if its
    content hash differs from the recorded one.

    @param path the source
    @param fingerprint the size, modification time and content hash that qcc recorded for it
    @param qmod_mtime the modification time of the module, to compare a source that cannot be read with
    @param xsink for cancellation

    @return true if the source has changed
*/
static bool qore_module_source_changed(const std::string& path, const QoreAOTModuleSourceFingerprint& fingerprint,
        int64 qmod_mtime, ExceptionSink& xsink) {
    QoreAOTSourceStatFingerprint st;
    // a source that does not exist is not checked, as without a fingerprint
    if (!getAOTSourceStatFingerprint(path.c_str(), st)) {
        return false;
    }
    if (st.size == fingerprint.size && st.mtime_ns == fingerprint.mtime_ns) {
        return false;
    }
    if (st.size != fingerprint.size) {
        return true;
    }
    uint64_t hash;
    if (!qore_module_source_hash(path, st, hash, xsink)) {
        // a source that cannot be read is compared by its modification time, as without a fingerprint
        return !xsink && qore_module_file_newer(path, qmod_mtime);
    }
    return hash != fingerprint.hash;
}

//! Returns the target and the prerequisites of a Make-style dependency file written by qcc (\c --depfile)
/** The file has one rule, <tt>target: prerequisite...</tt>; a space or backslash in a path is escaped with a
    backslash, and a backslash before a line break continues the rule

    @param path the dependency file
    @param target set to the target of the rule, without its escapes
    @param deps set to the prerequisites of the rule, without their escapes

    @return false if the file cannot be read, or has no rule or a rule without a target
*/
static bool qore_read_module_depfile(const std::string& path, std::string& target, std::vector<std::string>& deps) {
    FILE* fp = qore_open_regular_file(path.c_str());
    if (!fp) {
        return false;
    }
    std::string content;
    char buf[4096];
    size_t len;
    // a dependency file is small; one that is larger than any qcc writes is not read
    static constexpr size_t max_size = 16 * 1024 * 1024;
    while ((len = fread(buf, 1, sizeof buf, fp)) > 0) {
        content.append(buf, len);
        if (content.size() > max_size) {
            fclose(fp);
            return false;
        }
    }
    bool error = ferror(fp);
    fclose(fp);
    if (error) {
        return false;
    }

    // the target ends at the first colon that is not escaped
    target.clear();
    size_t i = 0;
    for (; i < content.size(); ++i) {
        char c = content[i];
        if (c == '\\' && i + 1 < content.size()) {
            char n = content[i + 1];
            ++i;
            if (n == '\n' || n == '\r') {
                // a target is on one line
                return false;
            }
            target += n;
        } else if (c == ':') {
            break;
        } else if (c == '\n' || c == '\r') {
            // a line without a colon is no rule
            return false;
        } else if (c != ' ' && c != '\t') {
            target += c;
        } else if (!target.empty()) {
            // an unescaped blank ends the target; only blanks may follow it before the colon
            size_t j = i;
            while (j < content.size() && (content[j] == ' ' || content[j] == '\t')) {
                ++j;
            }
            if (j == content.size() || content[j] != ':') {
                return false;
            }
            i = j;
            break;
        }
    }
    if (i == content.size() || target.empty()) {
        return false;
    }
    std::string dep;
    for (++i; i < content.size(); ++i) {
        char c = content[i];
        if (c == '\\' && i + 1 < content.size()) {
            char n = content[i + 1];
            if (n == '\n' || n == '\r') {
                // a line continuation separates prerequisites
                c = ' ';
            } else {
                dep += n;
                ++i;
                continue;
            }
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!dep.empty()) {
                deps.push_back(dep);
                dep.clear();
            }
            continue;
        }
        dep += c;
    }
    if (!dep.empty()) {
        deps.push_back(dep);
    }
    return true;
}
#endif

bool qore_aot_file_content_hash(const char* path, uint64_t& hash, ExceptionSink* xsink) {
    std::unique_ptr<FILE, int (*)(FILE*)> fp(qore_open_regular_file(path), fclose);
    if (!fp) {
        return false;
    }
    XXH64_state_t state;
    XXH64_reset(&state, 0);
    std::vector<char> buf(65536);
    size_t len;
    size_t blocks = 0;
    while ((len = fread(buf.data(), 1, buf.size(), fp.get())) > 0) {
        XXH64_update(&state, buf.data(), len);
        if (xsink && !(++blocks % 100) && qore_check_cancel(xsink, "AOT module source hash")) {
            return false;
        }
    }
    if (ferror(fp.get())) {
        return false;
    }
    hash = XXH64_digest(&state);
    return true;
}

bool qore_aot_write_module_source_fingerprints(const std::string& depfile, const std::vector<std::string>& deps,
        std::string& error) {
    std::string content = QORE_AOT_MODULE_FINGERPRINT_HEADER "\n";
    ExceptionSink xsink;
    for (size_t i = 0; i < deps.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(&xsink, "AOT module source fingerprints")) {
            break;
        }
        const std::string& dep = deps[i];
        if (dep.empty() || dep.find_first_of("\r\n") != std::string::npos) {
            continue;
        }
        QoreAOTSourceStatFingerprint st;
        if (!getAOTSourceStatFingerprint(dep.c_str(), st)) {
            continue;
        }
        uint64_t hash;
        if (!qore_aot_file_content_hash(dep.c_str(), hash, &xsink)) {
            if (xsink) {
                break;
            }
            continue;
        }
        // a file that changed while it was hashed is not recorded
        QoreAOTSourceStatFingerprint after;
        if (!getAOTSourceStatFingerprint(dep.c_str(), after) || after.size != st.size
                || after.mtime_ns != st.mtime_ns) {
            continue;
        }
        char fields[64];
        snprintf(fields, sizeof fields, "%llu %llu %016llx ", static_cast<unsigned long long>(st.size),
            static_cast<unsigned long long>(st.mtime_ns), static_cast<unsigned long long>(hash));
        content += fields;
        content += dep;
        content += '\n';
    }
    if (xsink) {
        xsink.clear();
        error = "operation cancelled while writing the AOT module source fingerprints for '" + depfile + "'";
        return false;
    }

    std::string path = depfile + QORE_AOT_MODULE_FINGERPRINT_SUFFIX;
    std::string tmp = path + ".tmp." + std::to_string(static_cast<long long>(getpid()));
    {
        std::unique_ptr<FILE, int (*)(FILE*)> fp(qore_fopen_internal(tmp.c_str(), "wb"), fclose);
        if (!fp) {
            error = "cannot open '" + tmp + "' for writing: " + strerror(errno);
            return false;
        }
        if (fwrite(content.data(), 1, content.size(), fp.get()) != content.size()) {
            error = "cannot write '" + tmp + "': " + strerror(errno);
            fp.reset();
            unlink(tmp.c_str());
            return false;
        }
        if (fclose(fp.release())) {
            error = "cannot close '" + tmp + "': " + strerror(errno);
            unlink(tmp.c_str());
            return false;
        }
    }
    if (rename(tmp.c_str(), path.c_str())) {
        error = "cannot replace '" + path + "': " + strerror(errno);
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool qore_aot_read_module_source_fingerprints(const std::string& path,
        std::map<std::string, QoreAOTModuleSourceFingerprint>& fingerprints) {
    std::unique_ptr<FILE, int (*)(FILE*)> fp(qore_open_regular_file(path.c_str()), fclose);
    if (!fp) {
        return false;
    }
    std::string content;
    char buf[4096];
    size_t len;
    // a fingerprint file is small; one that is larger than any qcc writes is not read
    static constexpr size_t max_size = 64 * 1024 * 1024;
    while ((len = fread(buf, 1, sizeof buf, fp.get())) > 0) {
        content.append(buf, len);
        if (content.size() > max_size) {
            return false;
        }
    }
    if (ferror(fp.get())) {
        return false;
    }
    fp.reset();

    size_t eol = content.find('\n');
    if (eol == std::string::npos || content.compare(0, eol, QORE_AOT_MODULE_FINGERPRINT_HEADER)) {
        return false;
    }
    std::map<std::string, QoreAOTModuleSourceFingerprint> rv;
    for (size_t start = eol + 1; start < content.size(); start = eol + 1) {
        eol = content.find('\n', start);
        if (eol == std::string::npos) {
            // a line without its line break is incomplete
            return false;
        }
        std::string line = content.substr(start, eol - start);
        const char* p = line.c_str();
        QoreAOTModuleSourceFingerprint f;
        char* end;
        errno = 0;
        f.size = strtoull(p, &end, 10);
        if (end == p || *end != ' ' || errno) {
            return false;
        }
        p = end + 1;
        f.mtime_ns = strtoull(p, &end, 10);
        if (end == p || *end != ' ' || errno) {
            return false;
        }
        p = end + 1;
        f.hash = strtoull(p, &end, 16);
        if (end - p != 16 || *end != ' ' || errno) {
            return false;
        }
        p = end + 1;
        if (!*p) {
            return false;
        }
        rv[p] = f;
    }
    fingerprints.swap(rv);
    return true;
}

#ifndef _Q_WINDOWS
//! Returns true if the target of a module dependency file is the given module
/** @param depfile the path of the dependency file
    @param depfile_target the target of its rule; a relative target is relative to the directory of \a depfile
    @param module the module, as a path whose symbolic links are resolved

    @return true if both resolve to the same file
*/
static bool qore_module_depfile_names_module(const std::string& depfile, const std::string& depfile_target,
        const std::string& module) {
    std::string path = depfile_target;
    if (path[0] != QORE_DIR_SEP) {
        size_t sep = depfile.rfind(QORE_DIR_SEP);
        path = (sep == std::string::npos ? std::string(".") : depfile.substr(0, sep)) + QORE_DIR_SEP_STR + path;
    }
    char* resolved = realpath(path.c_str(), nullptr);
    if (!resolved) {
        return false;
    }
    char* resolved_module = realpath(module.c_str(), nullptr);
    if (!resolved_module) {
        free(resolved);
        return false;
    }
    bool rv = !strcmp(resolved, resolved_module);
    free(resolved);
    free(resolved_module);
    return rv;
}
#endif

bool qore_aot_read_module_depfile(const std::string& qmod, std::vector<std::string>& deps) {
    deps.clear();
#ifdef _Q_WINDOWS
    return false;
#else
    char* resolved = realpath(qmod.c_str(), nullptr);
    if (!resolved) {
        return false;
    }
    std::string target_module = resolved;
    free(resolved);
    std::string depfile = target_module + ".d";
    std::string target;
    if (!qore_read_module_depfile(depfile, target, deps) || !qore_module_depfile_names_module(depfile, target,
            target_module)) {
        deps.clear();
        return false;
    }
    return true;
#endif
}

#ifndef _Q_WINDOWS
//! Returns the physical path of a file or directory, or an empty string if it does not exist
static std::string qore_module_physical_path(const std::string& path) {
    std::unique_ptr<char, decltype(&free)> resolved(realpath(path.c_str(), nullptr), &free);
    return resolved ? std::string(resolved.get()) : std::string();
}

namespace {
//! The CMake build tree that this libqore was built in, if it is in one (see qore_own_build_tree())
struct QoreOwnBuildTree {
    //! the physical path of the build directory, which holds libqore and its \c qlib-qmod directory, or empty
    std::string build_dir;
    //! the physical path of the \c qlib directory of the source tree that the build was configured from, or empty
    std::string source_qlib;
};
}

//! The physical path of the directory of this libqore, set by qore_init_libqore_dir() (see qore_own_build_tree())
/** Allocated once and never freed, so that a module loaded while static objects are destroyed at exit still finds
    it
*/
static const std::string* qore_libqore_dir = nullptr;

//! Sets the physical path of the directory of this libqore; called when the library is initialized
/** The path that the dynamic linker gives for the library can be relative (a library found through a relative
    \c LD_LIBRARY_PATH entry on Linux): it is resolved when the library is initialized, before the program can
    change its working directory, as the module directories are (see QoreModuleManager::setTrustedModuleDirs()).

    @param lib_path the physical path of this libqore if the caller has it (qore_init() resolves it for its check of
    duplicate libraries), or nullptr: dladdr() is then called, which costs as much as the rest of the module manager's
    initialization with glibc, whose dladdr() reads every dynamic symbol of the library
*/
static void qore_init_libqore_dir(const char* lib_path) {
    // set by an earlier initialization of the library
    if (qore_libqore_dir) {
        return;
    }
    std::string lib;
    if (lib_path && *lib_path) {
        // canonical unless realpath() failed for it
        lib = *lib_path == '/' ? std::string(lib_path) : qore_module_physical_path(lib_path);
    } else {
        Dl_info info;
        if (!dladdr(reinterpret_cast<void*>(&qore_init_libqore_dir), &info) || !info.dli_fname) {
            return;
        }
        lib = qore_module_physical_path(info.dli_fname);
    }
    size_t sep = lib.rfind('/');
    if (sep != std::string::npos && sep) {
        qore_libqore_dir = new std::string(lib.substr(0, sep));
    }
}

//! Returns the CMake build tree that this libqore was built in
/** A libqore in a build tree is in the build directory, which holds the \c CMakeCache.txt that names the source tree
    the build was configured from (\c CMAKE_HOME_DIRECTORY).  An installed libqore, or one copied elsewhere, has no
    \c CMakeCache.txt next to it and is in no build tree; nor is one that a multi-configuration generator puts in a
    directory of each configuration (<tt>build/Release/</tt>).  The \c CMakeCache.txt is read once per process, at
    the first AOT module that is a symbolic link or the first missing AOT module path of a module search (see
    qore_own_build_qmod() and qore_find_build_qmod()).
*/
static const QoreOwnBuildTree& qore_own_build_tree() {
    // allocated once and never freed (see qore_libqore_dir)
    static const QoreOwnBuildTree* tree = []() -> const QoreOwnBuildTree* {
        // released when it is returned, so that it is freed if the work below throws
        std::unique_ptr<QoreOwnBuildTree> rv(new QoreOwnBuildTree);
        if (!qore_libqore_dir) {
            return rv.release();
        }
        // read without blocking on a FIFO with the name of the file, and not inherited by a child process
        std::string cache_path = *qore_libqore_dir + "/CMakeCache.txt";
        int fd = qore_move_internal_descriptor(open(cache_path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        if (fd < 0) {
            return rv.release();
        }
        // a deleter of its own: decltype(&fclose) carries attributes of fclose() that GCC warns about
        struct FileCloser {
            void operator()(FILE* f) const {
                fclose(f);
            }
        };
        struct stat sb;
        std::unique_ptr<FILE, FileCloser> cache;
        if (!fstat(fd, &sb) && S_ISREG(sb.st_mode)) {
            cache.reset(fdopen(fd, "r"));
        }
        if (!cache) {
            close(fd);
            return rv.release();
        }
        static const char home_key[] = "CMAKE_HOME_DIRECTORY:INTERNAL=";
        static const size_t home_key_len = sizeof(home_key) - 1;
        // the line buffer that getline() allocates
        struct LineBuffer {
            char* buf = nullptr;
            size_t cap = 0;
            ~LineBuffer() {
                free(buf);
            }
        } line;
        std::string home;
        ssize_t len;
        while ((len = getline(&line.buf, &line.cap, cache.get())) >= 0) {
            if (static_cast<size_t>(len) > home_key_len && !strncmp(line.buf, home_key, home_key_len)) {
                home.assign(line.buf + home_key_len, len - home_key_len);
                while (!home.empty() && (home.back() == '\n' || home.back() == '\r')) {
                    home.pop_back();
                }
                break;
            }
        }
        if (home.empty()) {
            return rv.release();
        }
        std::string source_qlib = qore_module_physical_path(home + "/qlib");
        if (source_qlib.empty()) {
            return rv.release();
        }
        rv->build_dir = *qore_libqore_dir;
        rv->source_qlib = std::move(source_qlib);
        return rv.release();
    }();
    return *tree;
}

//! How an AOT module found in the module path relates to the build tree of this libqore
enum class QoreBuildQmodLink {
    //! the module is not a link into another build of this libqore's source tree: it is used as found
    USE,
    //! the module is a link into another build: this build's module is used instead
    OWN,
    //! the module is a link into another build, and this build has no such module: it is not used
    SKIP,
};

//! Returns which AOT module of a build tree the loader uses for one that it found in the module path (qore#7030)
/** Each build of a source tree links the AOT modules that it builds into the source \c qlib directory
    (\c QORE_AOT_LINK_SOURCE_MODULES), where the in-tree tests find them first: \c qlib/<name>.qmod, or
    \c qlib/<name>/<name>.qmod for a module in a directory of its own, links to the same path in the build's
    \c qlib-qmod directory.  The links are shared by all the builds of the tree (\c build/ and \c build-debug/, for
    example), and each build points them to its own modules, so they lead to the build that was built last; modules
    compiled against another libqore and other binary modules fail to load, or run code compiled for another build.

    So when this libqore is in a build tree, a link in its source tree's \c qlib directory that leads elsewhere than
    to its own module is replaced by the module at the same path in its own \c qlib-qmod directory: a process loads
    only the modules of the build of its libqore, whichever build linked them last.  If its build has no such module
    (one that it does not build, or a build without AOT modules), the link is not used, and the loader goes on as if
    it were not there (it finds the module's source in the same directory).  A module that is not a symbolic link, a
    link outside the source tree's \c qlib directory (that of another source tree, such as that of a module built
    outside the Qore source tree), and any module loaded by an installed libqore are used as found.

    @param qmod_path the path of an AOT module found in the module path
    @param own_path set to the physical path of this build's module for QoreBuildQmodLink::OWN

    @return how the module is used
*/
static QoreBuildQmodLink qore_own_build_qmod(const char* qmod_path, std::string& own_path) {
    // an AOT module (no other file in the module path is linked by a build)
    size_t qmod_len = strlen(qmod_path);
    if (qmod_len <= 5 || strcmp(qmod_path + qmod_len - 5, ".qmod")) {
        return QoreBuildQmodLink::USE;
    }
    struct stat lsb;
    if (lstat(qmod_path, &lsb) || !S_ISLNK(lsb.st_mode)) {
        return QoreBuildQmodLink::USE;
    }
    const QoreOwnBuildTree& tree = qore_own_build_tree();
    if (tree.build_dir.empty()) {
        return QoreBuildQmodLink::USE;
    }
    // the directory of the link, which must be the source qlib directory or one below it
    std::string path = qmod_path;
    size_t sep = path.rfind('/');
    std::string dir = sep == std::string::npos ? std::string(".") : (sep ? path.substr(0, sep) : std::string("/"));
    std::string base = sep == std::string::npos ? path : path.substr(sep + 1);
    std::string link_dir = qore_module_physical_path(dir);
    if (link_dir.empty()) {
        return QoreBuildQmodLink::USE;
    }
    std::string rel;
    if (link_dir != tree.source_qlib) {
        if (link_dir.size() <= tree.source_qlib.size()
                || link_dir.compare(0, tree.source_qlib.size(), tree.source_qlib)
                || link_dir[tree.source_qlib.size()] != '/') {
            return QoreBuildQmodLink::USE;
        }
        rel = link_dir.substr(tree.source_qlib.size());
    }
    rel += "/";
    rel += base;
    // only a link of a build: one to the module at the same path in the qlib-qmod directory of a build
    std::string target = qore_module_physical_path(path);
    if (target.empty()) {
        // a link whose target is gone (the other build was removed): its target as the link names it, so that this
        // build's module is used
        char buf[PATH_MAX];
        ssize_t len = readlink(qmod_path, buf, sizeof(buf));
        if (len <= 0 || static_cast<size_t>(len) >= sizeof(buf)) {
            return QoreBuildQmodLink::USE;
        }
        target.assign(buf, len);
        if (target[0] != '/') {
            target = link_dir + "/" + target;
        }
    }
    static const char qmod_dir[] = "/qlib-qmod";
    std::string build_rel = qmod_dir + rel;
    if (target.size() <= build_rel.size()
            || target.compare(target.size() - build_rel.size(), std::string::npos, build_rel)) {
        return QoreBuildQmodLink::USE;
    }
    std::string own = qore_module_physical_path(tree.build_dir + qmod_dir + rel);
    if (!own.empty() && own == target) {
        return QoreBuildQmodLink::USE;
    }
    struct stat sb;
    if (own.empty() || stat(own.c_str(), &sb) || !S_ISREG(sb.st_mode)) {
        printd(1, "qore_own_build_qmod() '%s' links to '%s', not into this libqore's build '%s', which has no such "
            "module: not using it\n", qmod_path, target.c_str(), tree.build_dir.c_str());
        return QoreBuildQmodLink::SKIP;
    }
    printd(1, "qore_own_build_qmod() '%s' links to '%s', not into this libqore's build '%s': using '%s'\n",
        qmod_path, target.c_str(), tree.build_dir.c_str(), own.c_str());
    own_path = std::move(own);
    return QoreBuildQmodLink::OWN;
}
#endif

//! Applies qore_own_build_qmod() to an AOT module found in the module path
/** @param path the path of the module found; replaced by the path of this build's module when the module is a link
    into another build
    @param found_path set to the path of the module found when \a path is replaced, else left empty: whether the
    module is library code is decided by the path where it was found, which is in the module path (a link in the
    source qlib directory), while this build's module is in its qlib-qmod directory, which the module path need not
    have (see QoreModuleManager::loadBinaryModuleFromPath())

    @return true if the module is not to be used (a link into another build, which this build does not have)
*/
static bool qore_skip_other_build_qmod(QoreString& path, QoreString& found_path) {
#ifdef _Q_WINDOWS
    return false;
#else
    std::string own;
    switch (qore_own_build_qmod(path.c_str(), own)) {
        case QoreBuildQmodLink::OWN:
            found_path = path;
            path.set(own.c_str());
            return false;
        case QoreBuildQmodLink::SKIP:
            return true;
        case QoreBuildQmodLink::USE:
            break;
    }
    return false;
#endif
}

//! Returns true if the loader uses an AOT module for a path in a module directory, applying qore_own_build_qmod()
/** @param path the path of the module; replaced by the path of this build's module when it is a link into another
    build
    @param found_path set as by qore_skip_other_build_qmod()
    @param sb set to the status of the module used

    @return true if a module is used: a file at \a path, or this build's module for a link into another build, also
    when the target of the link is gone (the other build was removed); false if there is none, or if the link is not
    used (see qore_own_build_qmod())
*/
static bool qore_find_build_qmod(QoreString& path, QoreString& found_path, struct stat& sb) {
    if (!stat(path.c_str(), &sb)) {
        if (qore_skip_other_build_qmod(path, found_path)) {
            return false;
        }
        return found_path.empty() || !stat(path.c_str(), &sb);
    }
#ifdef _Q_WINDOWS
    return false;
#else
    // a link whose target is gone is looked at only by a libqore in a build tree, which has links in its source tree:
    // otherwise the search looks no further than stat() for a path that does not exist
    // only an AOT module path (no other file in the module path is linked by a build)
    size_t len = path.size();
    if (len <= 5 || strcmp(path.c_str() + len - 5, ".qmod")) {
        return false;
    }
    struct stat lsb;
    if (qore_own_build_tree().build_dir.empty() || lstat(path.c_str(), &lsb) || !S_ISLNK(lsb.st_mode)) {
        return false;
    }
    if (qore_skip_other_build_qmod(path, found_path) || found_path.empty()) {
        found_path.clear();
        return false;
    }
    return !stat(path.c_str(), &sb);
#endif
}

//! Returns true if a source of an AOT module of a build tree has changed since the module was compiled
/** A build tree links the AOT modules it builds into the source \c qlib directory (\c QORE_AOT_LINK_SOURCE_MODULES),
    where the in-tree tests find them before the module sources, and the test runner puts the directory of the built
    modules (\c build/qlib-qmod) first in the module path; without this check, a module built before one of its
    sources was changed would run the old code without any sign of it.  A module that is a symbolic link is checked,
    and a module that is a regular file is checked if qcc wrote a dependency file next to it
    (<tt>\<module\>.d</tt>), as the build of a tree does.  An installed module has no dependency file (the install
    rules remove it, see QoreMacros.cmake), so it is never checked; nor is a module compiled with
    <tt>qcc --compile-module</tt> without <tt>--depfile</tt>.  A dependency file is used only if the target of its rule
    is the module checked (for a link, the module it resolves to): a dependency file copied next to another module,
    with a build tree copied to an installation, is not that module's and is ignored, as if there were none.

    The sources are the files listed in the dependency file that qcc wrote next to the module it links to, or next to
    the module itself (<tt>\<module\>.d</tt>), which include the sources of the modules it depends on.  A source has changed if its
    content differs from the content it had when the module was compiled, as recorded by qcc in the fingerprint file
    next to the dependency file (see QoreModuleSourceFingerprints.h): a source whose size and modification time are those
    recorded is not read, and one with only another modification time, as after a checkout or a copy of a build tree,
    is compared by its content hash.  A source that has no fingerprint, or a module without a fingerprint file, is
    compared by its modification time: a source that is newer than the module has changed.  For a linked module
    without a dependency file, the main source of the module and, for a module in a directory of its own, the module
    sources in that directory are compared by their modification time.

    The check is skipped if the Program cannot access the filesystem; a file that the filesystem policy of a sandbox
    does not allow to be read is not checked.

    @param qmod_path the path of the AOT module: found in the module path, or named by its path
    @param source_dir the directory where the source module was found, which the check of a linked module without a
    dependency file compares (\c \<source_dir\>/\<name\>.qm, or the module directory \c \<source_dir\>/\<name\>/);
    for a module without a source module to load instead, the directory of \a qmod_path, where such a check finds
    no source
    @param name the name of the module
    @param pgm the Program loading the module, if any
    @param stale_source set to a source that has changed since the module was compiled
    @param xsink for cancellation

    @return true if a source has changed since the module was compiled
*/
static bool qore_build_aot_module_is_stale(const char* qmod_path, const std::string& source_dir, const char* name,
        const QoreProgram* pgm, std::string& stale_source, ExceptionSink& xsink) {
#ifdef _Q_WINDOWS
    return false;
#else
    // a Program without filesystem access does not even look at the file
    if (pgm && (pgm->getParseOptions() & PO_NO_FILESYSTEM)) {
        return false;
    }
    struct stat lsb;
    if (lstat(qmod_path, &lsb)) {
        return false;
    }
    const bool linked = S_ISLNK(lsb.st_mode);
    if (!linked && !S_ISREG(lsb.st_mode)) {
        return false;
    }
    std::string target;
    if (linked) {
        char* resolved = realpath(qmod_path, nullptr);
        if (!resolved) {
            return false;
        }
        target = resolved;
        free(resolved);
    } else {
        target = qmod_path;
    }
    struct stat sb;
    if (stat(target.c_str(), &sb) || !S_ISREG(sb.st_mode)) {
        return false;
    }
    int64 qmod_mtime = qore_module_stat_mtime_ns(sb);

    // every file is checked against the filesystem policy of a sandbox; a file that cannot be read is not checked
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    auto allowed = [&smh](const std::string& path) -> bool {
        if (!smh) {
            return true;
        }
        ExceptionSink sandbox_xsink;
        QoreAccessProbe probe(sandbox_xsink);
        if (smh->checkFilesystemAccess(path.c_str(), QSEC_READ, &sandbox_xsink)) {
            return true;
        }
        sandbox_xsink.clear();
        return false;
    };

    std::string depfile = target + ".d";
    if (!allowed(depfile)) {
        return false;
    }

    // a module that is a regular file is checked only with its dependency file
    if (!linked) {
        struct stat dsb;
        if (stat(depfile.c_str(), &dsb) || !S_ISREG(dsb.st_mode)) {
            return false;
        }
    }

    // A dependency file describes the module that is its rule's target, and only that one: a copy next to another
    // module (a build tree's qlib-qmod copied to an installation with cp -a or rsync -a, which also keep the
    // modification times) names the module it was written for, whose sources have changed since the copy was
    // made, and must not make the copy look out of date.  So the dependency file is used only when its target is
    // the module checked here: the module itself, or for a link the module that it resolves to.  A relative target
    // is taken relative to the directory of the dependency file.  One that does not name it is not used, as if
    // there were none; the target of a file that cannot be read, or of one without a rule, is not compared.
    std::vector<std::string> deps;
    std::string depfile_target;
    bool use_depfile = qore_read_module_depfile(depfile, depfile_target, deps);
    if (use_depfile && !qore_module_depfile_names_module(depfile, depfile_target, target)) {
        printd(1, "qore_build_aot_module_is_stale() '%s': ignoring dependency file '%s', whose target '%s' is "
            "another module\n", qmod_path, depfile.c_str(), depfile_target.c_str());
        use_depfile = false;
        deps.clear();
    }
    if (use_depfile) {
        // the size, modification time and content hash of each source when the module was compiled, as qcc recorded
        // them next to the dependency file; without them, or for a source without one, a source that is newer than
        // the module has changed
        std::map<std::string, QoreAOTModuleSourceFingerprint> fingerprints;
        std::string fingerprint_file = depfile + QORE_AOT_MODULE_FINGERPRINT_SUFFIX;
        if (allowed(fingerprint_file)) {
            qore_aot_read_module_source_fingerprints(fingerprint_file, fingerprints);
        }
        for (size_t i = 0; i < deps.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(&xsink, "AOT module source check")) {
                return false;
            }
            if (!allowed(deps[i])) {
                continue;
            }
            auto fi = fingerprints.find(deps[i]);
            bool changed = fi == fingerprints.end()
                ? qore_module_file_newer(deps[i], qmod_mtime)
                : qore_module_source_changed(deps[i], fi->second, qmod_mtime, xsink);
            if (xsink) {
                return false;
            }
            if (changed) {
                stale_source = deps[i];
                return true;
            }
        }
        return false;
    }

    // a regular file whose dependency file cannot be read is not checked
    if (!linked) {
        return false;
    }

    // without a dependency file, the sources of the linked module itself are checked
    std::string main_source = source_dir + QORE_DIR_SEP_STR + name + ".qm";
    if (allowed(main_source) && qore_module_file_newer(main_source, qmod_mtime)) {
        stale_source = main_source;
        return true;
    }
    std::string module_dir = source_dir + QORE_DIR_SEP_STR + name;
    if (!allowed(module_dir)) {
        return false;
    }
    DIR* dir = qore_opendir_internal(module_dir.c_str());
    if (!dir) {
        return false;
    }
    bool stale = false;
    size_t count = 0;
    while (struct dirent* de = readdir(dir)) {
        if (++count % 100 == 0 && qore_check_cancel(&xsink, "AOT module source check")) {
            break;
        }
        size_t len = strlen(de->d_name);
        if (len < 4 || (strcmp(de->d_name + len - 3, ".qm") && strcmp(de->d_name + len - 3, ".qc"))) {
            continue;
        }
        std::string path = module_dir + QORE_DIR_SEP_STR + de->d_name;
        if (allowed(path) && qore_module_file_newer(path, qmod_mtime)) {
            stale_source = path;
            stale = true;
            break;
        }
    }
    closedir(dir);
    return stale;
#endif
}

#ifndef _Q_WINDOWS
//! Returns true if a module loaded from \a file is the module that an AOT module was compiled against
/** @param name the name of the module
    @param file the real path of the file the module was loaded from
    @param compiled_against the real paths of the files that the depfile of the AOT module lists
    @param allowed returns false for a file that the filesystem policy of a sandbox does not allow to be read
*/
static bool qore_aot_dependency_is_compiled_one(const std::string& name, const std::string& file, bool is_aot,
        const std::set<std::string>& compiled_against,
        const std::map<std::string, QoreAOTModuleSourceFingerprint>& fingerprints,
        const std::function<bool(const std::string&)>& allowed) {
    // a source module, a binary module, or an AOT module listed as itself (--depfile-module-deps=artifact)
    if (compiled_against.count(file)) {
        return true;
    }
    size_t file_sep = file.rfind(QORE_DIR_SEP);
    std::string file_base = file_sep == std::string::npos ? file : file.substr(file_sep + 1);
    // a copy of a file compiled against, with the same name, size and content (a link farm, an installed copy); this
    // is the only other file that counts for a native binary module too: AOT code depends on more of a native module
    // than the names of its symbols (constants folded into it, the variants and hashdecls it was compiled against,
    // purity flags), and the module API version in the name of its file is not the version of the module, so another
    // build of it is a different module
    {
        const std::string& base = file_base;
        struct stat fsb;
        bool have_hash = false;
        uint64_t hash = 0;
        if (!stat(file.c_str(), &fsb) && S_ISREG(fsb.st_mode)) {
            for (const auto& i : fingerprints) {
                size_t isep = i.first.rfind(QORE_DIR_SEP);
                if (i.first.compare(isep == std::string::npos ? 0 : isep + 1, std::string::npos, base)
                        || i.second.size != static_cast<uint64_t>(fsb.st_size)) {
                    continue;
                }
                if (!have_hash) {
                    if (!qore_aot_file_content_hash(file.c_str(), hash, nullptr)) {
                        break;
                    }
                    have_hash = true;
                }
                if (hash == i.second.hash) {
                    return true;
                }
            }
        }
    }
    struct stat sb;
    if (!stat(file.c_str(), &sb) && S_ISDIR(sb.st_mode)) {
        // a module directory: its main source
        return compiled_against.count(file + QORE_DIR_SEP_STR + name + ".qm") > 0;
    }
    // an AOT module of a build tree: its own sources must be those the module was compiled against
    if (file.size() <= 5 || file.compare(file.size() - 5, 5, ".qmod")) {
        return false;
    }
    if (!allowed(file + ".d")) {
        // not checked
        return true;
    }
    std::vector<std::string> deps;
    if (!qore_aot_read_module_depfile(file, deps)) {
        // an AOT module without its depfile (an installed module, or one compiled by hand without --depfile) is not
        // checked, as the loader does not check such a module's own sources either: what it was compiled from is not
        // known; a native binary module of another name or API version is a different module than the file listed
        return is_aot;
    }
    // the module's main source names its own sources: the file, or the directory of a module directory
    std::string main_name = name + ".qm";
    std::string root;
    bool dir = false;
    for (const std::string& dep : deps) {
        size_t sep = dep.rfind(QORE_DIR_SEP);
        if (sep == std::string::npos || dep.compare(sep + 1, std::string::npos, main_name)) {
            continue;
        }
        std::string parent = dep.substr(0, sep);
        size_t psep = parent.rfind(QORE_DIR_SEP);
        dir = psep != std::string::npos && !parent.compare(psep + 1, std::string::npos, name);
        root = dir ? parent : dep;
        break;
    }
    if (root.empty()) {
        return false;
    }
    for (const std::string& dep : deps) {
        bool own = dir ? !dep.compare(0, root.size() + 1, root + QORE_DIR_SEP_STR) : dep == root;
        if (own && !compiled_against.count(dep)) {
            return false;
        }
    }
    return true;
}
#endif

std::string QoreModuleManager::findModuleFileUnlocked(const char* name, QoreProgram* pgm) {
    // the search path of loadModuleIntern(): for the dependencies of an AOT module, which are checked in its
    // QoreModulePathScope, its own directories with those of the Program
    std::vector<const std::string*> search_paths;
    std::vector<std::string> prepended, appended;
    qore_program_private::getEffectiveModulePathLists(pgm, prepended, appended);
    for (const std::string& p : prepended) {
        search_paths.push_back(&p);
    }
    for (const std::string& p : moduleDirList) {
        search_paths.push_back(&p);
    }
    for (const std::string& p : appended) {
        search_paths.push_back(&p);
    }
    struct stat sb;
    auto exists = [&sb](const QoreString& p) -> bool {
        return !stat(p.c_str(), &sb) && S_ISREG(sb.st_mode);
    };
    // the order of loadModuleIntern(): in each directory, the binary forms (with each API version, then without),
    // then those in a directory of the module's name, then the source, then a module directory
    for (const std::string* dir : search_paths) {
        for (const char* sub : {"", name}) {
            for (unsigned ai = 0; ai <= qore_mod_api_list_len; ++ai) {
                QoreString str(*dir);
                if (*sub) {
                    str.sprintf(QORE_DIR_SEP_STR "%s", sub);
                }
                str.sprintf(QORE_DIR_SEP_STR "%s", name);
                if (ai < qore_mod_api_list_len) {
                    str.sprintf("-api-%d.%d.qmod", qore_mod_api_list[ai].major, qore_mod_api_list[ai].minor);
                } else {
                    str.concat(".qmod");
                }
                // the module that loadModuleIntern() uses: this build's for a link into another build (qore#7030)
                QoreString found_link;
                if (qore_find_build_qmod(str, found_link, sb) && S_ISREG(sb.st_mode)) {
                    return str.c_str();
                }
            }
        }
        QoreString str(*dir);
        str.sprintf(QORE_DIR_SEP_STR "%s.qm", name);
        if (exists(str)) {
            return str.c_str();
        }
        str = *dir;
        str.sprintf(QORE_DIR_SEP_STR "%s", name);
        if (!stat(str.c_str(), &sb) && S_ISDIR(sb.st_mode) && has_separated_module_main(str.c_str(), name)) {
            return str.c_str();
        }
    }
    return std::string();
}

bool QoreModuleManager::checkAOTModuleDependencyFiles(ExceptionSink& xsink, const char* path, const char* feature,
        const QoreAOTModuleFileInfo& aot_info, QoreProgram* pgm, std::string& stale_desc) {
#ifndef _Q_WINDOWS
    if (pgm && (pgm->getParseOptions() & PO_NO_FILESYSTEM)) {
        return false;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    std::function<bool(const std::string&)> allowed = [&smh](const std::string& file) -> bool {
        if (!smh) {
            return true;
        }
        ExceptionSink sandbox_xsink;
        QoreAccessProbe probe(sandbox_xsink);
        if (smh->checkFilesystemAccess(file.c_str(), QSEC_READ, &sandbox_xsink)) {
            return true;
        }
        sandbox_xsink.clear();
        return false;
    };
    char* resolved = realpath(path, nullptr);
    if (!resolved) {
        return false;
    }
    std::string target = resolved;
    free(resolved);
    if (!allowed(target + ".d")) {
        return false;
    }
    // only a module of a build tree, with the depfile qcc wrote for it, is checked
    std::vector<std::string> deps;
    if (!qore_aot_read_module_depfile(target, deps)) {
        return false;
    }
    // qcc writes the real paths of the files (see write_depfile() in qcc-main.cpp), so they are compared as they are
    std::set<std::string> compiled_against(deps.begin(), deps.end());
    // the content of each file when the module was compiled, by which a copy of one is recognized
    std::map<std::string, QoreAOTModuleSourceFingerprint> fingerprints;
    if (allowed(target + ".d" QORE_AOT_MODULE_FINGERPRINT_SUFFIX)) {
        qore_aot_read_module_source_fingerprints(target + ".d" QORE_AOT_MODULE_FINGERPRINT_SUFFIX, fingerprints);
    }
    // every module the AOT module was compiled with: the dependencies of its descriptor, and the modules its metadata
    // names, which are those it requires directly or not and those they re-export (a re-exported module is not a
    // dependency of the descriptor, and a module further down the chain can be loaded from another file while its
    // dependent comes from its source); qcc names them, as the files of the depfile do not say which of them are
    // modules (an %include file can have the name of one)
    std::set<std::string> names(aot_info.dependencies.begin(), aot_info.dependencies.end());
    names.insert(aot_info.compiled_with.begin(), aot_info.compiled_with.end());
    names.erase(feature);
    names.erase("qore");
    size_t count = 0;
    for (const std::string& name : names) {
        if (++count % 10 == 0 && qore_check_cancel(&xsink, "AOT module dependency file check")) {
            return false;
        }
        // a module that is loaded is used as it is; one that is not is found as loadModuleIntern() would find it
        std::string file;
        bool is_aot = false;
        QoreAbstractModule* m = findModuleUnlocked(name.c_str());
        if (m) {
            const char* fn = m->getFileName();
            // a builtin module has no file
            if (!fn || !*fn || *fn == '<') {
                continue;
            }
            file = fn;
            is_aot = !m->isUser() && m->isBuiltin() && static_cast<QoreBuiltinModule*>(m)->isAot();
        } else {
            // as the AOT module's initialization will load it: with its own module path directives too, which the
            // caller's QoreModulePathScope adds
            file = findModuleFileUnlocked(name.c_str(), pgm);
            if (file.empty()) {
                continue;
            }
        }
        char* r = realpath(file.c_str(), nullptr);
        if (r) {
            file = r;
            free(r);
        }
        // a file the sandbox does not let the loader read is neither read nor checked
        if (!allowed(file)) {
            continue;
        }
        if (!m && file.size() > 5 && !file.compare(file.size() - 5, 5, ".qmod")) {
            QoreAOTModuleFileInfo info;
            std::string error;
            is_aot = qoreAOTReadModuleInfo(file, info, error) == QoreAOTModuleInfoStatus::FOUND;
        }
        // a module loaded from its optional-module variant (<module>.without-<name>...qmod) is the module that the
        // AOT module was compiled against, without the declarations that the missing optional modules give it: an
        // AOT module that uses one of them fails when it is initialized, and its source is loaded then (qore#7005)
        if (m && is_aot) {
            size_t slash = file.rfind('/');
            size_t without = file.find(".without-", slash == std::string::npos ? 0 : slash);
            if (without != std::string::npos && file.size() > 5 && !file.compare(file.size() - 5, 5, ".qmod")
                    && compiled_against.count(file.substr(0, without) + ".qmod")) {
                continue;
            }
        }
        if (!qore_aot_dependency_is_compiled_one(name, file, is_aot, compiled_against, fingerprints, allowed)) {
            // the file is named as the code requesting the load may see it (qore#7507)
            stale_desc = std::string("it was compiled against other files of module '") + name + "' than '"
                + qore_msg_path(file.c_str()) + "', which is loaded for it now";
            return true;
        }
    }
#endif
    return false;
}

//! Raises the warning for an AOT module that is not loaded because one of its sources has changed
static void qore_warn_stale_aot_module(ExceptionSink& xsink, ExceptionSink& wsink, int warning_mask,
        const char* name, const char* qmod_path, const char* source_path, const char* stale_source) {
    // the warning is always reported, as the module that is run is not the one the build tree provides (see
    // qore_report_module_load_warning())
    qore_report_module_load_warning(xsink, &xsink == &wsink ? nullptr : &wsink, warning_mask, true,
        "BINARY-MODULE-SOURCE-FALLBACK", name, new QoreStringNodeMaker("AOT module '%s' for feature '%s' is out of "
        "date: its source '%s' has changed since it was compiled; loading source module '%s' instead; rebuild the "
        "AOT module", qore_msg_path(qmod_path).c_str(), name, qore_msg_path(stale_source).c_str(),
        qore_msg_path(source_path).c_str()));
}

static bool qore_find_user_module_source(const std::string& dir, const char* name, QoreString& source_path,
        bool& separated) {
    struct stat sb;

    source_path.sprintf("%s" QORE_DIR_SEP_STR "%s.qm", dir.c_str(), name);
    if (!stat(source_path.c_str(), &sb) && S_ISREG(sb.st_mode)) {
        separated = false;
        return true;
    }

    source_path.clear();
    source_path.sprintf("%s" QORE_DIR_SEP_STR "%s", dir.c_str(), name);
    if (!stat(source_path.c_str(), &sb) && S_ISDIR(sb.st_mode) && has_separated_module_main(source_path.c_str(), name)) {
        separated = true;
        return true;
    }

    return false;
}

//! Sets dir to the directory of a separated module whose entry source is the explicit path given
/** An explicit path such as `<module-dir>/<feature>/<feature>.qm` names the entry source of a separated module, which
    is the directory with its sibling .qc and .ql files; loading only the entry file leaves the module incomplete.

    @return true if the path is the entry source of a separated module, in which case dir is set to its directory
*/
static bool qore_explicit_source_is_separated_main(const char* path, const char* feature, QoreString& dir) {
    dir.clear();
    const char* sep = q_find_last_path_sep(path);
    if (!sep) {
        return false;
    }
    dir = path;
    dir.terminate(sep - path);
    if (strcmp(q_basenameptr(dir.c_str()), feature) || !has_separated_module_main(dir.c_str(), feature)) {
        dir.clear();
        return false;
    }
    return true;
}

static bool qore_find_explicit_qmod_source(const char* path, const char* feature, QoreString& source_path,
        QoreString& separated_path) {
    separated_path.clear();
    size_t len = strlen(path);
    if (len <= 5 || strcasecmp(path + len - 5, ".qmod")) {
        return false;
    }

    source_path = path;
    source_path.terminate(len - 5);
    source_path.concat(".qm");

    struct stat sb;
    if (stat(source_path.c_str(), &sb) || !S_ISREG(sb.st_mode)) {
        return false;
    }

    // An explicit path such as `<module-dir>/<feature>/<feature>.qmod`
    // refers to a separated module. The source fallback must load the parent
    // directory so that all sibling .qc and .ql files are parsed as well.
    qore_explicit_source_is_separated_main(source_path.c_str(), feature, separated_path);
    return true;
}

ModuleReExportHelper::ModuleReExportHelper(QoreAbstractModule* mi, bool reexp) : m(set_reexport(mi, reexp, reexport)) {
    //printd(5, "ModuleReExportHelper::ModuleReExportHelper() %p '%s' (reexp: %d) to %p '%s' (reexp: %d)\n", mi, mi ? mi->getName() : "n/a", reexp, m, m ? m->getName() : "n/a", reexport);
    if (m && mi && reexp) {
        //printd(5, "ModuleReExportHelper::ModuleReExportHelper() adding '%s' to '%s'\n", mi->getName(), m->getName());
        m->addModuleReExport(mi->getName());
    }
}

ModuleReExportHelper::~ModuleReExportHelper() {
    set_reexport(m, reexport);
}

const char* qore_child_module_status_string(ChildModuleStatus status) {
    switch (status) {
        case CMS_PENDING: return "pending";
        case CMS_ATTACHED: return "attached";
        case CMS_ABSENT: return "absent";
        case CMS_SKIPPED: return "skipped";
        case CMS_FAILED: return "failed";
    }
    assert(false);
    return "unknown";
}

void qore_get_module_spec_name(const char* spec, QoreString& name) {
    name.clear();
    const char* p = strchrs(spec, "<>=");
    if (p) {
        name.concat(spec, p - spec);
    } else {
        name.concat(spec);
    }
    name.trim();
}

void QoreAbstractModule::setChildModules(const std::vector<std::string>& specs) {
    for (const std::string& spec : specs) {
        QoreString cname;
        qore_get_module_spec_name(spec.c_str(), cname);
        if (cname.empty()) {
            continue;
        }
        // ignore duplicate declarations; the parser rejects duplicates in a single module, but the same
        // module object can also receive declarations from a module description function
        bool dup = false;
        for (const ChildModuleInfo& c : children) {
            if (c.name == cname.c_str()) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        children.push_back(ChildModuleInfo(spec.c_str(), cname.c_str()));
    }
}

QoreHashNode* QoreAbstractModule::getHashIntern(bool with_filename) const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    qore_hash_private* ph = qore_hash_private::get(**h);

    // the paths of the module are external information
    if (with_filename) {
        ph->setKeyValueIntern("filename", new QoreStringNode(filename));
        ph->setKeyValueIntern("path", new QoreStringNode(path));
    }
    ph->setKeyValueIntern("name", new QoreStringNode(name));
    ph->setKeyValueIntern("desc", new QoreStringNode(desc));
    ph->setKeyValueIntern("version", new QoreStringNode(*version_list));
    ph->setKeyValueIntern("author", new QoreStringNode(author));
    if (!url.empty())
        ph->setKeyValueIntern("url", new QoreStringNode(url));
    if (!license.empty())
        ph->setKeyValueIntern("license", new QoreStringNode(license));
    if (!rmod.empty()) {
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
        for (name_vec_t::const_iterator i = rmod.begin(), e = rmod.end(); i != e; ++i)
            l->push(new QoreStringNode(*i), nullptr);
        ph->setKeyValueIntern("reexported-modules", l.release());
    }
    if (!reqmod.empty()) {
        // the direct requirements of the module (#7796)
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
        for (const std::string& r : reqmod) {
            l->push(new QoreStringNode(r), nullptr);
        }
        ph->setKeyValueIntern("required-modules", l.release());
    }
    if (!children.empty()) {
        // child modules declared with %try-child-module, keyed by feature name in declaration order
        ReferenceHolder<QoreHashNode> ch(new QoreHashNode(autoTypeInfo), nullptr);
        qore_hash_private* pch = qore_hash_private::get(**ch);
        for (const ChildModuleInfo& c : children) {
            ReferenceHolder<QoreHashNode> ci(new QoreHashNode(autoTypeInfo), nullptr);
            qore_hash_private* pci = qore_hash_private::get(**ci);
            pci->setKeyValueIntern("spec", new QoreStringNode(c.spec));
            pci->setKeyValueIntern("status", new QoreStringNode(qore_child_module_status_string(c.status)));
            if (!c.err.empty()) {
                pci->setKeyValueIntern("err", new QoreStringNode(c.err));
            }
            if (!c.desc.empty()) {
                // code restricted from external information is not given a description that names files of the host
                // (qore#7507)
                pci->setKeyValueIntern("desc", new QoreStringNode(with_filename || c.desc_restricted_safe ? c.desc
                    : std::string("the child module failed to load; the description of the error names files of the "
                        "host, which code restricted from external information is not given")));
            }
            pch->setKeyValueIntern(c.name.c_str(), ci.release());
        }
        ph->setKeyValueIntern("child-modules", ch.release());
    }
    ph->setKeyValueIntern("injected", injected);
    ph->setKeyValueIntern("reinjected", reinjected);
    // whether the module is library code (qore#7860)
    ph->setKeyValueIntern("library", trusted);
    // a module whose initialization failed stays registered, but cannot be loaded (qore#10144)
    if (isInitFailed()) {
        ph->setKeyValueIntern("init_failed", true);
    }

    return h.release();
}

void QoreAbstractModule::reexport(ExceptionSink& xsink, QoreProgram* pgm) const {
    // import also any modules that should be reexported from the loaded module
    for (name_vec_t::const_iterator i = rmod.begin(), e = rmod.end(); i != e; ++i) {
        // Skip self-reexport: if the dep being reexported IS the module that owns
        // the target Program, loading it again would re-merge the module's own
        // user-public namespace into itself and raise "duplicate function" errors.
        //
        // This happens when a module M defines a runtime function that calls
        // `load_module(X)` (e.g. DataProvider::tryLoad → load_module("AmqpDataProvider"))
        // and X has `%requires(reexport) M`. getProgram() inside M's function
        // returns M.mod_pgm, so X's reexport tries to load M into M.mod_pgm.
        //
        // Supports both source user modules (QoreUserModule::getProgram()) and
        // AOT user modules (tracked in aot_module_map).
        QoreAbstractModule* dep_mi = QMM.findModuleUnlocked(i->c_str());
        if (dep_mi && dep_mi->isUser()
            && static_cast<QoreUserModule*>(dep_mi)->getProgram() == pgm) {
            continue;
        }
        if (qore_aot_get_module_pgm(i->c_str()) == pgm) {
            continue;
        }

        if (!qore_program_private::get(*pgm)->hasFeature(i->c_str())) {
            QMM.loadModuleForReexport(xsink, i->c_str(), pgm);
        }
    }
}

QoreModuleContext::QoreModuleContext(const char* n, qore_root_ns_private* n_rns, ExceptionSink& xs)
        : name(n), rns(n_rns), parent(get_module_context()), xsink(xs) {
}

void QoreModuleContext::error(const char* fmt, ...) {
    va_list args;
    QoreStringNode* err = new QoreStringNodeMaker("module '%s': ", name);

    while (true) {
        va_start(args, fmt);
        int rc = err->vsprintf(fmt, args);
        va_end(args);
        if (!rc)
            break;
    }

    xsink.raiseExceptionArg("MODULE-LOAD-ERROR", new QoreStringNode(name), err);
}

void QoreModuleContext::commit() {
    rns->commitModule(*this);

    mcfl.mcfl_t::clear();
    mcnl.mcnl_t::clear();
}

void qore_declare_child_module(const QoreProgramLocation* loc, const char* spec) {
    QoreModuleDefContext* qmd = get_module_def_context();
    if (!qmd) {
        // AOT-compiled modules re-parse their embedded source at runtime with the module context name set;
        // their child declarations arrive through the module description function instead, and the directive
        // is stripped from the embedded source, so ignore it here rather than failing the module load
        if (get_module_context_name()) {
            return;
        }
        parse_error(*loc, "the %%try-child-module parse directive can only be used in a user module");
        return;
    }
    qmd->addChild(loc, spec, get_module_context_name());
}

int QoreModuleDefContext::addChild(const QoreProgramLocation* loc, const char* spec, const char* mod_name) {
    QoreString cname;
    qore_get_module_spec_name(spec, cname);
    if (cname.empty()) {
        parse_error(*loc, "missing module name in the %%try-child-module declaration '%%try-child-module %s'",
            spec);
        return -1;
    }

    if (mod_name && !cname.compare(mod_name)) {
        parse_error(*loc, "module '%s' cannot declare itself as a child module with %%try-child-module",
            mod_name);
        return -1;
    }

    for (const std::string& i : child_vec) {
        QoreString iname;
        qore_get_module_spec_name(i.c_str(), iname);
        if (!iname.compare(cname.c_str())) {
            parse_error(*loc, "child module '%s' has already been declared with %%try-child-module in this "
                "module", cname.c_str());
            return -1;
        }
    }

    child_vec.push_back(spec);
    return 0;
}

int QoreModuleDefContext::set(const QoreProgramLocation* loc, const char* key, QoreValue val) {
    // the keys of a duplicate module declaration are not the module's; the duplicate is already a parse error
    if (ignore_keys) {
        return -1;
    }
    int err = 0;
    // special handling for "init" and "del"
    if (!strcmp(key, "init")) {
        if (init_c) {
            parse_error(*loc, "module key 'init' was given multiple times");
            err = -1;
        } else {
            // check type when code is committed
            init_c = val.refSelf();
            init_loc = loc;
        }
    } else if (!strcmp(key, "del")) {
        if (del_c) {
            parse_error(*loc, "module key 'del' was given multiple times");
            err = -1;
        } else {
            // check type when code is committed
            del_c = val.refSelf();
            del_loc = loc;
        }
    } else if (!strcmp(key, "domains")) {
        err = setDomains(loc, val);
    } else if (vset.find(key) == vset.end()) {
        parse_error(*loc, "module key '%s' is invalid", key);
        err = -1;
    } else if (vmap.find(key) != vmap.end()) {
        parse_error(*loc, "module key '%s' was given multiple times", key);
        err = -1;
    } else if (val.getType() != NT_STRING) {
        parse_error(*loc, "module key '%s' assigned type '%s' (expecting 'string')", key, val.getTypeName());
        err = -1;
    } else {
        QoreStringValueHelper str(val);
        vmap[key] = str->c_str();
    }

    return err;
}

int QoreModuleDefContext::setDomains(const QoreProgramLocation* loc, QoreValue val) {
    if (vmap.find("domains") != vmap.end()) {
        parse_error(*loc, "module key 'domains' was given multiple times");
        return -1;
    }
    if (val.getType() != NT_STRING) {
        parse_error(*loc, "module key 'domains' assigned type '%s' (expecting 'string')", val.getTypeName());
        return -1;
    }
    QoreStringValueHelper str(val);
    vmap["domains"] = str->c_str();

    // only restrictions can be declared: not the options that allow functionality (PO_ALLOW_*) nor PO_IN_MODULE,
    // which every module has
    static constexpr int64 not_declarable = QDOM_INJECTION | QDOM_DEBUGGER | QDOM_IN_MODULE;
    int64 dom = QDOM_DEFAULT;
    int err = 0;
    const char* p = str->c_str();
    while (true) {
        const char* e = strchr(p, ',');
        std::string name = e ? std::string(p, e - p) : std::string(p);
        // trim spaces
        size_t b = name.find_first_not_of(" \t");
        size_t l = name.find_last_not_of(" \t");
        name = b == std::string::npos ? std::string() : name.substr(b, l - b + 1);
        int64 d = name.empty() ? -1 : qore_get_source_domain(name.c_str());
        if (d <= 0 || (d & not_declarable)) {
            parse_error(*loc, "module key 'domains': '%s' is not a functional domain that a module can declare; give "
                "restricted domains without the QDOM_ prefix, separated by commas "
                "(ex: \"PROCESS_CONTROL,THREAD_CONTROL\")", name.c_str());
            err = -1;
        } else {
            dom |= d;
        }
        if (!e) {
            break;
        }
        p = e + 1;
    }
    if (err) {
        return err;
    }

    // a module from the process-wide module path (library code) does not inherit these restrictions from the
    // Program loading it; the declaration is recorded in any case so that an AOT image of the module has it
    applyDomains(dom);
    return 0;
}

int64 QoreModuleDefContext::applyDomains(int64 dom) {
    return qore_program_private::setModuleOwnDomains(*getProgram(), dom, qore_module_load_is_trusted());
}

int64 QoreUserModuleDefContextHelper::applyDomains(int64 dom) {
    // the restrictions inherited from the Program loading the module are removed only for library code
    int64 removed = qore_program_private::setModuleOwnDomains(*pgm->pgm, dom, qore_module_load_is_trusted());
    // the module header's own restrictions (MOD_HEADER_PO), which the module sets for its header code, do not
    // restrict the declared domains: the header's init and del closures may use them, unless they are inherited
    int64 header_only = dom & header_po.getLo();
    if (header_only && header_frame.isLinked()) {
        header_frame.add &= ~QoreParseOptions(header_only);
    }
    return removed;
}

// called only during parsing
int QoreModuleDefContext::parseInit() {
    int err = 0;
    if (init_c) {
        err = initClosure(init_loc, init_c, "init");
    }
    if (del_c) {
        if (initClosure(del_loc, del_c, "del") && !err) {
            err = -1;
        }
    }
    return err;
}

int QoreModuleDefContext::initClosure(const QoreProgramLocation* loc, QoreValue& c, const char* n) {
    // the closure has the domains that the header declares, also if it was written before the domains key
    class HeaderClosureInitHelper {
    public:
        HeaderClosureInitHelper(QoreProgram* pgm) : pgm(pgm) {
            if (pgm) {
                prev = qore_program_private::setModuleHeaderClosureInit(*pgm, true);
            }
        }
        ~HeaderClosureInitHelper() {
            if (pgm) {
                qore_program_private::setModuleHeaderClosureInit(*pgm, prev);
            }
        }
    private:
        QoreProgram* pgm;
        bool prev = false;
    } closure_init_helper(::getProgram());
    // initialize closure
    QoreParseContext parse_context;
    // check for local variables at the top level - this can only happen if the expresion is not a closure
    int err = parse_init_value(c, parse_context);
    if (parse_context.lvids) {
        parseException(*loc, "ILLEGAL-LOCAL-VAR", "local variables may not be declared in module '%s' code", n);
        // discard variables immediately
        for (int i = 0; i < parse_context.lvids; ++i) {
            pop_local_var();
        }
        if (!err) {
            err = -1;
        }
    }

    qore_type_t t = c.getType();
    if (t != NT_CLOSURE && t != NT_FUNCREF) {
        parse_error(*loc, "the module '%s' key must be assigned to a closure or call reference (got type '%s')", n,
            c.getTypeName());
        if (!err) {
            err = -1;
        }
    }
    return err;
}

int QoreModuleDefContext::init(QoreProgram& pgm, ExceptionSink& xsink) {
    if (!init_c) {
        return 0;
    }

    {
        ProgramThreadCountContextHelper tch(&xsink, &pgm, true);
        if (xsink) {
            return -1;
        }
        // the loading Program does not run the init closure on its own behalf: it runs with the module's options,
        // not with the restrictions of the code that loads the module
        QoreModuleLifecycleBarrierHelper lifecycle_barrier;
        LoadTimeParseOptionsHelper lifecycle_po(pgm.getParseOptions());
        // the init closure is part of the module's initialization: for a module loaded at run time, the call Program
        // context is still the loading code's, and the frames of the calls that the closure makes name the module's
        // Program, as those of the rest of its initialization do (qore#7289)
        QoreModuleInitFramesHelper init_frames;
        init_frames.set(&pgm);

        ValueHolder cn(init_c.eval(&xsink), &xsink);
        assert(!xsink);
        assert(cn->getType() == NT_RUNTIME_CLOSURE || cn->getType() == NT_FUNCREF);
        cn->get<ResolvedCallReferenceNode>()->invoke(0, &xsink).discard(&xsink);
    }

    return xsink ? -1 : 0;
}

AbstractQoreNode* QoreModuleDefContext::takeDel() {
    if (!del_c) {
        return nullptr;
    }

    AbstractQoreNode* rv = del_c.get<AbstractQoreNode>();
    del_c.clear();
    return rv;
}

QoreModuleContextHelper::QoreModuleContextHelper(const char* name, QoreProgram* pgm, ExceptionSink& xsink)
        : QoreModuleContext(name, qore_root_ns_private::get(*(pgm->getRootNS())), xsink) {
    set_module_context(this);
}

QoreModuleContextHelper::~QoreModuleContextHelper() {
    set_module_context(parent);
}

QoreUserModuleDefContextHelper::QoreUserModuleDefContextHelper(const char* name, const char* path, QoreProgram* p,
        ExceptionSink& xs, QoreModuleRecordLock rlock)
        : mod_name(name), old_name(set_module_context_name(name)), old_path(set_module_context_path(path)),
        pgm(qore_program_private::get(*p)), xsink(xs), dup(false), rlock(rlock) {
    try {
        if (rlock == QMRL_HELD) {
            QMM.getUserModuleRegistration(name, saved_reg);
        } else {
            QMM.getUserModuleRegistrationLocked(name, saved_reg);
        }
        // a module that is compiled has its name reserved while it is parsed, as one that is loaded (#7808); last, as
        // the destructor, which releases it, does not run if the constructor throws
        if (rlock == QMRL_LOCK) {
            name_reserved = QMM.reserveCompiledModuleName(name, xs);
        }
    } catch (...) {
        // the destructor does not run: restore the module context here
        set_module_context_name(old_name);
        set_module_context_path(old_path);
        throw;
    }
}

bool QoreModuleManager::reserveCompiledModuleName(const char* name, ExceptionSink& xsink) {
    AutoLocker al(mutex);
    module_load_map_t::iterator i = module_load_map.find(name);
    if (i != module_load_map.end()) {
        ModuleLoadEntry& e = i->second;
        if (e.state == MLS_INITIALIZING) {
            if (e.owner_tid == q_gettid()) {
                // this thread is loading the module: its load reserves the name
                return false;
            }
            xsink.raiseException("LOAD-MODULE-ERROR", "cannot compile module '%s': a module of the same name is "
                "being loaded in another thread", name);
            return false;
        }
        // a terminal entry kept for the threads waiting on it: reopened in place, as ModuleLoadMapHelper does, so
        // that their count is kept
        e.owner_tid = q_gettid();
        e.state = MLS_INITIALIZING;
        e.err.clear();
        e.desc.clear();
        e.err_sandboxed = false;
        e.err_pgm_id = 0;
        e.loader_pgm_id = 0;
        return true;
    }
    module_load_map.insert(module_load_map_t::value_type(name, ModuleLoadEntry(q_gettid())));
    return true;
}

void QoreModuleManager::releaseCompiledModuleName(const char* name) {
    AutoLocker al(mutex);
    module_load_map_t::iterator i = module_load_map.find(name);
    assert(i != module_load_map.end());
    if (i == module_load_map.end()) {
        return;
    }
    assert(i->second.owner_tid == q_gettid() && i->second.state == MLS_INITIALIZING);
    // the module was compiled, not loaded: a thread waiting for it finds no module registered and loads it, as after
    // a load that registered nothing
    i->second.state = MLS_LOADED;
    endModuleLoadWaits(i->second);
    if (module_load_waiting) {
        module_load_cond.broadcast();
    }
    if (!i->second.waiters) {
        module_load_map.erase(i);
    }
}

const QoreProgram* QoreUserModuleDefContextHelper::getDefinitionProgram() const {
    return pgm->pgm;
}

bool QoreModuleManager::isUserModuleContext(const char* name, bool binary_context) {
    QoreAbstractModule* mi = findModuleUnlocked(name);
    if (mi) {
        return mi->isUser();
    }
    // a module is registered only once its source has been parsed, and it loads the modules it requires while it is
    // parsed: it is then the module of the thread's module definition context; the module context name set for the
    // initialization of an AOT module does not change it
    QoreModuleDefContext* qmd = get_module_def_context();
    if (!qmd) {
        return false;
    }
    // every module definition context is a QoreUserModuleDefContextHelper, also that of a binary module (QMRL_BINARY)
    const QoreUserModuleDefContextHelper* uqmd = static_cast<QoreUserModuleDefContextHelper*>(qmd);
    // the source of an AOT module initialized with the legacy entry point is parsed in a definition context, but the
    // module is a binary module, which delUser() does not delete, so a user module dependency of it would never be
    // released (#5953); the user modules that an AOT module requires are tracked by the AOT module state
    if (!binary_context && uqmd->isBinaryModuleContext()) {
        return false;
    }
    const char* def_name = uqmd->getModuleName();
    return def_name && !strcmp(def_name, name);
}

void QoreModuleManager::trySetUserBinaryModuleDependency(const char* name) {
    // the mutex must be held by this thread; trylock() only shows that it is locked, by any thread
    assert(mutex.trylock());
    const char* old_name = get_module_context_name();
    // a binary module that an AOT module requires is recorded as for a user module, so it is deleted after it
    if (old_name && strcmp(old_name, name) && isUserModuleContext(old_name, true)) {
        binary_user_dep_map.addDep(name, old_name);
        // required while the requiring module is parsed: not only at run time (qore#6251)
        runtime_dep_map.removeDep(name, old_name);
    }
}

void QoreModuleManager::trySetModuleProgramUserDependencyLocked(const QoreProgram* pgm, const char* name) {
    AutoLocker al(mutex);
    for (module_map_t::const_iterator i = map.begin(), e = map.end(); i != e; ++i) {
        if (i->second->getModuleProgram() != pgm) {
            continue;
        }
        if (i->second->isUser()) {
            // the original of a reinjected module is deleted with the module that replaced it (delOrig()), which
            // releases only its own records: the module that replaced it is recorded as requiring the module
            const QoreAbstractModule* m = i->second;
            while (m->getPrev()) {
                m = m->getPrev();
            }
            const char* requirer = m->getName();
            if (!strcmp(requirer, name)) {
                return;
            }
            // a user module that the loaded module requires is not recorded as requiring it: it would make a cycle,
            // which delUser() breaks at one of its modules anyway
            if (!hasUserModuleDependencyPath(requirer, name)) {
                // a requirement that is new is a requirement at run time only, and one that was marked so stays one
                // (qore#6251)
                const bool run_time_only = !rmd_map.hasDep(requirer, name) || runtime_dep_map.hasDep(name, requirer);
                setUserModuleDependency(name, requirer);
                if (run_time_only) {
                    runtime_dep_map.addDep(name, requirer);
                }
            } else {
                // the module can be deleted first: the native modules that it requires are then required by the
                // module whose Program holds its declarations (qore#7310)
                runtime_importer_map.addDep(name, requirer);
            }
        } else if (strcmp(i->first, name) && !aot_user_dep_map.addDep(name, i->first)) {
            runtime_dep_map.addDep(name, i->first);
        }
        return;
    }
}

void QoreModuleManager::trySetUserModuleDependency(const QoreAbstractModule* mi) {
    // the mutex must be held by this thread; trylock() only shows that it is locked, by any thread
    assert(mutex.trylock());
    if (!mi->isUser()) {
        return;
    }

    const char* old_name = get_module_context_name();
    if (old_name && isUserModuleContext(old_name)) {
        setUserModuleDependency(mi->getName(), old_name);
    }
    trySetUserModule(mi->getName());
}

void QoreUserModuleDefContextHelper::setNameInit(const QoreProgramLocation* loc, const char* name) {
    assert(loc);
    // the scanner declares the module each time that it reads a module declaration in the parse of the module,
    // including its other files (those of a separated module, included files); a module is declared once (qore#7794)
    strmap_t::const_iterator i = vmap.find("name");
    if (i != vmap.end()) {
        assert(name_loc);
        parse_error(*loc, "duplicate module declaration '%s': module '%s' was already declared at %s:%d", name,
            i->second.c_str(), name_loc->getFile() ? name_loc->getFile() : "<unknown>", name_loc->start_line);
        // the keys parsed from now on are in this or another duplicate declaration, as the module was declared
        // already: they are ignored, so that a duplicate cannot add a closure or lift the module's restrictions with
        // its domains; this is not reset when a declaration closes, as the parser can read the next token first
        ignore_keys = true;
        return;
    }
    vmap["name"] = name;
    name_loc = loc;

    assert(!header_frame.isLinked());

    // the header's restrictions are scoped options of the parsing thread, which end with the header: the module's
    // other code and other threads do not have them (issue #6207)
    header_po = pgm->linkModuleHeaderFrame(header_frame, QoreParseOptions(MOD_HEADER_PO));
    // the header's own restrictions do not apply to the functional domains declared on user code
    qore_program_private::setModuleHeaderDomains(*pgm->pgm, header_po.getLo());
#ifdef DEBUG
    qore_dbg_parse_scope_begin(pgm->pgm, "header");
#endif
}

void QoreUserModuleDefContextHelper::close() {
    // the header's restrictions end; the restrictions that the header removed (domains) were removed from the
    // Program's own options when they were declared
    if (header_frame.isLinked()) {
        header_frame.unlink();
#ifdef DEBUG
        qore_dbg_parse_scope_end(pgm->pgm, "header");
#endif
    }
    // the modules registered from now on are loaded by the code after the header (qore#6351); the context is closed
    // again explicitly after the parse (by the compiler, for example), after those modules were loaded
    if (!pgm->module_header_closed) {
        pgm->module_header_close_seq = QMM.getModuleRegistrationSeq();
    }
    // a %set-time-zone directive after the header is checked against these options (qore#6270)
    pgm->module_header_closed = true;
    // mod_header_dom stays set: the header's closures are parse-initialized after the header with the options that
    // were in effect when they were parsed, which include the header's restrictions; no other code has them unless
    // the module sets them itself
}

void UniqueDirectoryList::addDirList(const char* str) {
    if (!str)
        return;

    // duplicate string for invasive searches
    QoreString plist(str);
    str = (char*)plist.c_str();

    const char* sep_chars;
#ifdef _Q_WINDOWS
    // suport both ";" and ":" for path separators on Windows
    sep_chars = ";:";
#else
    sep_chars = ":";
#endif

    // add each directory
    while (char* p = (char*)strchrs(str, sep_chars)) {
#ifdef _Q_WINDOWS
        // don't match ':' as the second character in a path as a path separator
        if (*p == ':' && qore_isalpha(*str) && (p == (str + 1))) {
            p = (char*)strchrs(p + 1, sep_chars);
            if (!p) {
                break;
            }
        }
#endif
        // ignore empty entries
        if (p != str) {
            *p = '\0';
            // add string to list
            push_back(str);
        }
        str = p + 1;
    }

    // add last directory
    if (*str) {
        push_back(str);
    }
}

static QoreStringNode* loadModuleError(const char* name, ExceptionSink& xsink) {
    QoreStringNode* rv = new QoreStringNodeMaker("failed to load module '%s':\n", name);
    qore_es_private::appendList(xsink, *rv);
    xsink.clear();
    return rv;
}

QoreProgram* QoreBuiltinModule::getModuleProgram() const {
    return qore_is_aot_user_module(name.c_str()) ? qore_aot_get_module_pgm(name.c_str()) : nullptr;
}

bool QoreBuiltinModule::reexportsInNamespaceInit() const {
    return qore_is_aot_user_module(name.c_str());
}

void QoreBuiltinModule::addToProgramImpl(QoreProgram* tpgm, ExceptionSink& xsink) const {
    QoreModuleContextHelper qmc(name.c_str(), tpgm, xsink);
    // issue #3592: must add feature first
    // Guard against double-registration: if module_ns_init already ran for this program
    // (e.g., loaded as a dependency of another module that shares this program), skip.
    if (qore_program_private::get(*tpgm)->hasFeature(name.c_str())) {
        qmc.commit();
        return;
    }
    // AOT user modules (source .qm compiled to .qmod binary form) export user-public
    // symbols that must be re-merged into each program's namespace tree via %requires.
    // Track them in userFeatureList so runtimeImportSystemApi() / setParent() do not
    // propagate them to child programs as though they were built-in features — which
    // would make child programs' %requires skip the per-program ns merge and leave
    // the module's user-public symbols missing from the child's namespace tree.
    const bool is_aot_user = qore_is_aot_user_module(name.c_str());
    if (is_aot_user) {
        qore_program_private::get(*tpgm)->addUserFeature(name.c_str());
    } else {
        tpgm->addFeature(name.c_str());
    }
    // an AOT module's namespace is merged whole or not at all: if std::bad_alloc is thrown before it is merged, the
    // Program does not have the module and can load it again (qore#9292)
    auto drop_feature = [tpgm, &qmc, this](void*) {
        if (!qmc.isNamespaceMerged()) {
            qore_program_private::get(*tpgm)->removeUserFeature(name.c_str());
        }
    };
    std::unique_ptr<void, decltype(drop_feature)> feature_guard(is_aot_user ? tpgm : nullptr, drop_feature);
    // a user module importing a binary module can hold objects of its classes, so it is deleted first; a module is
    // applied to a Program without the module manager's mutex, which the record takes (#5953)
    QMM.trySetUserBinaryModuleDependencyLocked(name.c_str());
    // the module whose Program it is applied to at run time requires it too (qore#5790)
    QMM.trySetModuleProgramBinaryDependencyLocked(tpgm, name.c_str());

    // Make sure getProgram() returns this Program when module_ns_init() is called.
    // A call-only context is not enough when a child Program loads a module from
    // a thread already running in its parent Program; getProgram() prefers
    // current_pgm over call_program_context.
    // The module's namespace is merged into the Program, which is only made current, not entered: the Program is
    // usually being parsed, and a module whose namespace initialization runs code of the Program enters it itself
    // (qore#6185; an AOT module does, see qore_aot_module_ns_init_impl())
    QoreProgramContextHelper pcch(tpgm);

    RootQoreNamespace* rns = tpgm->getRootNS();
    QoreNamespace* qns = tpgm->getQoreNS();

    if (is_aot_user) {
        // an AOT module from the process-wide module path is library code: its initialization, which runs when it is
        // first applied to a Program, belongs to no sandbox (see QoreModuleInitSandboxBarrierHelper)
        QoreModuleInitSandboxBarrierHelper init_barrier(isTrusted());
        if (init_barrier.failed()) {
            xsink.outOfMemory();
        } else {
            // the module's initialization runs under this barrier, not under the one of its load, which recorded
            // the module's own Program: it is recorded on this one too, so that a closure that the module's code
            // creates while only that code runs is a module-init closure, as for a module loaded from source; only
            // for a barrier of library code and a module Program that is library code (qore#7335)
            if (isTrusted()) {
                QoreProgram* mpgm = getModuleProgram();
                if (mpgm && qore_program_is_library_module(mpgm)) {
                    qore_module_init_set_program(mpgm);
                }
            }
            // an AOT module merges its namespace under its own fence and must not hold the write lock
            // across the deferred initialization that follows the merge; see qore_aot_module_ns_init_impl()
            module_ns_init(rns, qns, xsink);
        }
        // nothing was thrown: the feature is handled below
        (void)feature_guard.release();
    } else {
        // a binary module's namespace initialization writes directly into the target's committed
        // namespace (addSystemClass(), addConstant() and so on), which runtime lookups in the target
        // and threads importing from it read concurrently
        RuntimeNamespaceWriteLocker rnwl(*rns);
        module_ns_init(rns, qns, xsink);
    }

    if (xsink || qmc.hasError()) {
        // module_ns_init() may have registered classes, enums, constants into existing
        // namespaces via addSystemClass()/addEnum()/etc.  These direct modifications are
        // NOT tracked by QoreModuleContext and cannot be safely rolled back.
        // Commit partial changes to keep the namespace tree consistent.
        {
            RuntimeNamespaceWriteLocker rnwl(*rns);
            qmc.commit();
        }
        // A failed AOT init closure permanently marks the registered module as failed. Drop the
        // provisional feature so subsequent loads reach that check instead of reporting success
        // through either Program feature lookup (qore#9248). For other namespace errors keep the
        // feature to prevent a retry that would double-register the same items.
        if (is_aot_user && (isInitFailed() || !qmc.isNamespaceMerged())) {
            qore_program_private::get(*tpgm)->removeUserFeature(name.c_str());
            return;
        }
        qore_program_private::get(*tpgm)->commitFeature(name.c_str());
        return;
    }

    // commit all module changes
    {
        RuntimeNamespaceWriteLocker rnwl(*rns);
        qmc.commit();
    }

    // mark the feature as fully committed so the lock-free fast path in runTimeLoadModule() can see it
    qore_program_private::get(*tpgm)->commitFeature(name.c_str());
}

QoreHashNode* QoreBuiltinModule::getHash(bool with_filename) const {
    ReferenceHolder<QoreHashNode> h(getHashIntern(with_filename), nullptr);

    qore_hash_private* ph = qore_hash_private::get(**h);

    ph->setKeyValueIntern("user", false);
    ph->setKeyValueIntern("api_major", api_major);
    ph->setKeyValueIntern("api_minor", api_minor);
    // the restriction classes that the module's runtime enforces (qore#7832)
    ph->setKeyValueIntern("enforced_domains", enforced_dom);

    if (info) {
        ph->setKeyValueIntern("info", info->hashRefSelf());
    }

    return h.release();
}

namespace {
//! What was decided when a module was loaded, until the module is registered
struct QoreModuleLoadFrame {
    //! the module's feature name
    const char* feature;
    //! true if the module is library code (see QoreModuleManager::isTrustedModulePath())
    bool trusted;
    //! true if code that is not trusted chose the module (see QoreModuleManager::checkShadowingLoad())
    bool tenant_chosen;
    //! the sandbox of that code, if any; a reference owned by the helper
    QoreSandboxManager* owner;
    //! the ID of the Program of that code if it has no sandbox
    qore_program_id_t owner_pgm_id;
    //! the ID of the Program that the code of the module acts for (see qore_module_owner_program_id())
    qore_program_id_t code_pgm_id;
    //! the frame of the enclosing load in this thread, if any
    QoreModuleLoadFrame* prev;
    //! the canonical directory of library code of a library module loaded into a container of code that is not
    //! trusted, beneath which the module reads its resources when it is initialized (qore#7518); empty otherwise
    std::string library_root = std::string();
    //! true if the module is parsed with its own options, not those of the code loading it (qore#6874): library code
    //! that the module search found in a directory of the process-wide module path, or that code that is not
    //! restricted loads by a path; a file in such a directory that restricted code names by its path keeps the rule
    //! of a module that is not library code for its options (it can be any file beneath such a directory)
    bool own_options = false;
};

//! the innermost module load in progress in this thread
thread_local QoreModuleLoadFrame* module_load_frame = nullptr;

//! the load of the compiled module whose own load is not library code whose initialization runs in this thread, if any
/** see qore_module_load_untrusted_aot_init() (qore#7361)
*/
thread_local const QoreModuleLoadFrame* untrusted_aot_init_frame = nullptr;

//! Marks the initialization of a compiled module whose own load is not library code while it runs, also when it raises
class QoreUntrustedAOTInitHelper {
public:
    QoreUntrustedAOTInitHelper(bool active) : prev(untrusted_aot_init_frame) {
        if (active) {
            untrusted_aot_init_frame = module_load_frame;
        }
    }

    ~QoreUntrustedAOTInitHelper() {
        untrusted_aot_init_frame = prev;
    }

    QoreUntrustedAOTInitHelper(const QoreUntrustedAOTInitHelper&) = delete;
    QoreUntrustedAOTInitHelper& operator=(const QoreUntrustedAOTInitHelper&) = delete;

private:
    const QoreModuleLoadFrame* prev;
};

//! Records what was decided when a module is loaded, so that QoreModuleManager::addModule() records it on the module
class QoreModuleLoadFrameHelper {
public:
    //! takes over the reference of \a owner
    QoreModuleLoadFrameHelper(const char* feature, bool trusted, bool tenant_chosen = false,
            QoreSandboxManager* owner = nullptr, qore_program_id_t owner_pgm_id = QORE_NO_PROGRAM_ID)
            : frame{feature, trusted, tenant_chosen, owner, owner_pgm_id,
                (tenant_chosen && !owner) ? qore_module_owner_program_id() : QORE_NO_PROGRAM_ID, module_load_frame} {
        module_load_frame = &frame;
    }

    ~QoreModuleLoadFrameHelper() {
        assert(module_load_frame == &frame);
        module_load_frame = frame.prev;
        if (frame.owner) {
            frame.owner->deref(nullptr);
        }
    }

    //! records whether the module is parsed with its own options (see QoreModuleLoadFrame::own_options)
    void setOwnOptions(bool own) {
        frame.own_options = own;
    }

    //! sets the directory of library code beneath which a library module loaded into a container reads its resources
    void setLibraryRoot(const char* dir) {
        if (char* canon = realpath(dir, nullptr)) {
            frame.library_root = canon;
            free(canon);
        }
    }

private:
    QoreModuleLoadFrame frame;
};

//! returns true if the module that is being loaded on this thread is library code that no untrusted code chose
/** The commands that the source of such a module issues (its \c %module-cmd directives, and their replay when it is
    loaded compiled) are the library's own: the code that loads it does not issue them, and as module code is
    everywhere in %Qore they are judged by the sandbox, not by the parse options that the loader has.  A module that
    code which is not trusted chose by a path of its own is not library code (see isTrustedModulePath() and
    QoreAbstractModule::isTenantChosen()): its commands are judged by the restrictions of that code (issue #5699).
*/
bool qore_module_load_is_library() {
    const QoreModuleLoadFrame* f = module_load_frame;
    return f && f->trusted && !f->tenant_chosen;
}

//! returns true if the module that is being loaded on this thread is parsed with its own options (qore#6874)
/** Library code (qore_module_load_is_library()) that the module search found in a directory of the process-wide
    module path, or that code that is not restricted loads by a path (see QoreModuleLoadFrame::own_options)
*/
bool qore_module_load_has_own_options() {
    const QoreModuleLoadFrame* f = module_load_frame;
    return f && f->trusted && !f->tenant_chosen && f->own_options;
}

//! decides whether a library module is parsed with its own options; called before the module initialization barrier
//! is set, which hides the code that loads it (see QoreModuleLoadFrame::own_options)
/** @param searched true if the module was given by a path that leads to the module that the search for its name loads
    (see QoreModuleManager::isLibraryModuleLoad()): it is the same module, so it has its own options as when it is
    named
*/
bool qore_module_load_gets_own_options(bool trusted, const QoreModuleFoundIn* found_in, bool searched) {
    if (!trusted) {
        return false;
    }
    if (searched) {
        return true;
    }
    if (found_in && found_in->process_path) {
        return true;
    }
    if (!qore_caller_is_untrusted_module_loader()) {
        return true;
    }
    // a directory of library code that trusted code added to the module path of a Program in another spelling is the
    // same directory (qore#10198); one that the restricted code added is its choice (see tenant_path)
    return found_in && !found_in->tenant_path && QMM.isTrustedModuleDir(found_in->dir);
}
}

bool qore_module_load_is_trusted() {
    return module_load_frame && module_load_frame->trusted;
}

//! lists the source files of a separated library module as library code: without a sandbox policy (qore#7518)
static QoreListNode* list_library_module_sources(const char* dir, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    DIR* d = qore_opendir_internal(dir);
    if (!d) {
        int err = errno;
        xsink->raiseErrnoException("DIR-READ-ERROR", err, "cannot list the sources of module directory '%s'",
            qore_msg_path(dir).c_str());
        return nullptr;
    }
    std::set<std::string> names;
    {
        ON_BLOCK_EXIT(closedir, d);
        while (struct dirent* e = readdir(d)) {
            size_t len = strlen(e->d_name);
            if (len > 3 && (!strcmp(e->d_name + len - 3, ".qc") || !strcmp(e->d_name + len - 3, ".ql"))) {
                std::string path = std::string(dir) + "/" + e->d_name;
                struct stat sb;
                if (!stat(path.c_str(), &sb) && S_ISREG(sb.st_mode)) {
                    names.insert(e->d_name);
                }
            }
        }
    }
    for (const std::string& n : names) {
        rv->push(new QoreStringNode(n), xsink);
    }
    return rv.release();
}

//! checks a module path given by code that a sandbox governs against the policy of that code (qore#7518)
/** @return 0 if allowed or no policy applies, -1 if denied (an exception is raised)
*/
static int check_module_source_policy(const char* path, ExceptionSink& xsink) {
    if (!q_source_read_policy_applies()) {
        return 0;
    }
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    return smh && !smh->checkFilesystemAccess(path, QSEC_READ, &xsink) ? -1 : 0;
}

bool qore_module_load_is_untrusted() {
    return module_load_frame && !module_load_frame->trusted;
}

const char* qore_module_load_library_root() {
    return module_load_frame && !module_load_frame->trusted && !module_load_frame->library_root.empty()
        ? module_load_frame->library_root.c_str() : nullptr;
}

bool qore_module_load_untrusted_aot_init() {
    return untrusted_aot_init_frame && untrusted_aot_init_frame == module_load_frame;
}

void QoreModuleManager::addModule(QoreAbstractModule* m) {
    assert(map.find(m->getName()) == map.end());
    if (!m->load_recorded) {
        m->load_recorded = true;
        // the innermost load in this thread is the module's own, under its feature name; a private module was
        // renamed, and a module registered with no load in progress was not loaded from a file by this manager
        const QoreModuleLoadFrame* f = module_load_frame;
        if (f && (!strcmp(m->getName(), f->feature) || (m->getOrigName() && !strcmp(m->getOrigName(), f->feature)))) {
            m->trusted = f->trusted;
            if (f->tenant_chosen) {
                m->tenant_chosen = true;
                m->tenant_owner = f->owner;
                if (m->tenant_owner) {
                    m->tenant_owner->ref();
                }
                m->tenant_owner_pgm_id = f->owner_pgm_id;
            }
        } else {
            m->trusted = isTrustedModulePath(m->getFileName());
        }
    }
    // the first registration numbers the module: one registered again later (reinjected, or loaded privately) keeps
    // the number of its first load
    if (!m->reg_seq) {
        m->reg_seq = module_reg_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
    }
    m->reg_tid = q_gettid();
    map.insert(module_map_t::value_type(m->getName(), m));
    qore_clear_module_load_fail_cache();
    // the Program of a registered user module (source or AOT) is deleted only by cleanup: it gets module lifetime,
    // so calls into its code from other Programs need no reference to it (see qore_program_set_module_lifetime())
    if (QoreProgram* mpgm = m->getModuleProgram()) {
        qore_program_set_module_lifetime(*mpgm);
        // the name that identifies the module's code to the library code that it calls (qore#7302); a Program keeps
        // the name of the first module registered with it
        qore_program_private* mpp = qore_program_private::get(*mpgm);
        if (!mpp->module_name_set.load(std::memory_order_acquire)) {
            mpp->module_name = m->getName();
            mpp->module_name_set.store(true, std::memory_order_release);
        }
    }
    //printd(5, "QoreModuleManager::addModule() m: %p '%s'\n", m, m->getName());
}

QoreAbstractModule::~QoreAbstractModule() {
    //printd(5, "QoreAbstractModule::~QoreAbstractModule() this: %p name: %s\n", this, name.c_str());
    if (tenant_owner) {
        tenant_owner->deref(nullptr);
    }
    if (next) {
        assert(next->prev == this);
        next->prev = prev;
    }
    if (prev) {
        assert(prev->next == this);
        prev->next = next;
    }
}

void QoreUserModule::runDelCallback(ExceptionSink& xsink) {
    if (!del) {
        return;
    }
    // Claim del first to prevent double-execution if called from both Phase 0 and destructor
    AbstractQoreNode* d = del;
    del = nullptr;

    ProgramThreadCountContextHelper tch(&xsink, pgm, true);
    if (!xsink) {
        // the unloading Program does not run the del closure on its own behalf: it runs with the module's options
        QoreModuleLifecycleBarrierHelper lifecycle_barrier;
        LoadTimeParseOptionsHelper lifecycle_po(pgm->getParseOptions());
        ValueHolder cn(d->eval(&xsink), &xsink);
        assert(!xsink);
        if (!xsink) {
            assert(cn->getType() == NT_RUNTIME_CLOSURE || cn->getType() == NT_FUNCREF);
            cn->get<ResolvedCallReferenceNode>()->invoke(0, &xsink).discard(&xsink);
        }
    }
    d->deref(&xsink);
    xsink.handleExceptions();
}

QoreUserModule::~QoreUserModule() {
    //printd(5, "QoreUserModule::~QoreUserModule() this: %p name: %s\n", this, name.c_str());
    assert(pgm);
    ExceptionSink xsink;
    // del is normally already run by QoreModuleManager::delUser() Phase 0, but
    // guard here in case the module is destroyed outside the normal del path
    runDelCallback(xsink);
    init_c.discard(&xsink);
    init_c.clear();
    // issue #4816: Type objects in foreign modules can hold strong refs to
    // this program's data, so plain deref() can leave refcount > 0 at shutdown
    // — the destructor never runs, stranding the parse tree (namespaces,
    // classes, functions, constants, globals) until process exit.
    //
    // Run waitForTerminationAndClear() first. It takes plock, sets ptid,
    // runs the cleanup callback (breaks Type cycles via qore_release_type_refs),
    // then clears local vars and namespace data under the proper locking and
    // thread-termination discipline. This is the same path clear() uses when
    // refcount reaches zero — calling it explicitly forces that safe teardown
    // even when foreign strong refs are holding the program alive. The method
    // is already idempotent (guarded by `clr` / `ns_vars` / `ns_const` flags),
    // so the later clear() invoked by deref() → ROdereference() is a no-op.
    pgm->waitForTermination();
    qore_program_private::get(*pgm)->waitForTerminationAndClear(&xsink);
    pgm->deref(&xsink);
}

namespace {
//! Records a user module as a feature of the Program that it is merged into, for the time of the merge (qore#9292)
/** If the module is not merged, also because std::bad_alloc is thrown, the record is removed, so that the Program does
    not take the module for loaded and can load it again
*/
class UserModuleFeatureHelper {
public:
    UserModuleFeatureHelper(QoreProgram& pgm, const QoreString& name) : pgm(*qore_program_private::get(pgm)),
            name(name) {
        // the entry for commit() is made before the merge, so that the record of a merged module cannot fail
        std::set<std::string> entry_list;
        entry_list.insert(name.c_str());
        entry = entry_list.extract(entry_list.begin());
        this->pgm.addUserFeature(name.c_str());
    }

    ~UserModuleFeatureHelper() {
        if (entry) {
            pgm.removeUserFeature(name.c_str());
        }
    }

    UserModuleFeatureHelper(const UserModuleFeatureHelper&) = delete;
    UserModuleFeatureHelper& operator=(const UserModuleFeatureHelper&) = delete;

    //! marks the feature as fully committed so the lock-free fast path in runTimeLoadModule() can see it
    void commit() {
        pgm.commitFeature(std::move(entry));
        assert(!entry);
    }

private:
    qore_program_private& pgm;
    const QoreString& name;
    std::set<std::string>::node_type entry;
};
}

void QoreUserModule::addToProgramImpl(QoreProgram* tpgm, ExceptionSink& xsink) const {
    // a module that another Program has loaded is not checked against the restrictions of the Program importing it:
    // it is a capability that the host gave the Program, and its code runs with the restrictions of its callers as
    // well as its own; only the first load is checked (see QoreModuleManager::loadSeparatedModule())
    // issue #3592: must add feature first
    UserModuleFeatureHelper feature(*tpgm, name);

    QoreModuleContextHelper qmc(name.c_str(), tpgm, xsink);
    ProgramThreadCountContextHelper ptcch(&xsink, tpgm, false);
    if (xsink) {
        // rollback all module changes
        qmc.rollback();
        return;
    }

    RootQoreNamespace* target_root_ns = tpgm->getRootNS();
    RootQoreNamespace* source_root_ns = pgm->getRootNS();
    {
        // exclude runtime readers of the target namespace and runtime writers of the source while
        // they are merged; parse ownership, held by the caller, excludes only other writers of the
        // target
        RuntimeNamespaceMergeLocker rnml(*target_root_ns, *source_root_ns);

        qore_root_ns_private::scanMergeCommittedNamespace(*target_root_ns, *source_root_ns, qmc);

        if (qmc.hasError()) {
            // rollback all module changes
            qmc.rollback();
            return;
        }

        // commit all module changes
        qore_root_ns_private::copyMergeCommittedNamespace(*target_root_ns, *source_root_ns);
    }

    feature.commit();

    // a module is applied to a Program without the module manager's mutex, which the record takes (#5953)
    QMM.trySetUserModuleDependencyLocked(this);
    // the module whose Program it is applied to at run time requires it too (issue #6501)
    QMM.trySetModuleProgramUserDependencyLocked(tpgm, name.c_str());
}

// the context of the module command that the handler running on this thread is handling (issue #5699)
static thread_local const QoreModuleCommandContext* qore_module_command_context = nullptr;

QoreModuleCommandRestrictions::QoreModuleCommandRestrictions() : sandboxed(false) {
}

QoreModuleCommandRestrictions::QoreModuleCommandRestrictions(const QoreParseOptions& n_po, bool n_sandboxed)
        : po(n_po & getRestrictingOptions()), sandboxed(n_sandboxed) {
}

QoreModuleCommandRestrictions::QoreModuleCommandRestrictions(const QoreModuleCommandRestrictions& old)
        : po(old.po), sandboxed(old.sandboxed) {
}

QoreModuleCommandRestrictions& QoreModuleCommandRestrictions::operator=(const QoreModuleCommandRestrictions& old) {
    po = old.po;
    sandboxed = old.sandboxed;
    return *this;
}

QoreModuleCommandRestrictions::~QoreModuleCommandRestrictions() {
}

QoreParseOptions QoreModuleCommandRestrictions::getParseOptions() const {
    return po;
}

bool QoreModuleCommandRestrictions::isSandboxed() const {
    return sandboxed;
}

bool QoreModuleCommandRestrictions::isRestricted() const {
    return sandboxed || !!po;
}

bool QoreModuleCommandRestrictions::hasAny(const QoreParseOptions& mask) const {
    return !!(po & mask);
}

int QoreModuleCommandRestrictions::check(const QoreParseOptions& mask, bool sandboxed_denied, const char* err,
        const char* what, ExceptionSink* xsink) const {
    if (sandboxed_denied && sandboxed) {
        xsink->raiseException(err, "cannot %s: the command was issued by sandboxed code", what);
        return -1;
    }
    QoreParseOptions forbidden = po & mask;
    if (!!forbidden) {
        xsink->raiseException(err, "cannot %s: the code that issued the command has parse options that forbid it "
            "(0x" QLLX ", 0x" QLLX ")", what, forbidden.getLo(), forbidden.getHi());
        return -1;
    }
    return 0;
}

QoreParseOptions QoreModuleCommandRestrictions::getRestrictingOptions() {
    // the options that restrict a functional domain: not the options that grant something, nor the in-module domain
    // that only marks the Programs of modules
    const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    return restricting;
}

QoreModuleCommandContext::QoreModuleCommandContext(Origin n_origin, const QoreProgram* n_issuer,
        const QoreProgram* n_target, const QoreParseOptions& n_po, bool n_sandboxed, int64 n_sandbox_classes)
        : QoreModuleCommandRestrictions(n_po, n_sandboxed), origin(n_origin), issuer(n_issuer), target(n_target),
        sandbox_classes(n_sandbox_classes & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) {
}

int64 QoreModuleCommandContext::getSandboxRestrictedClasses() const {
    return sandbox_classes;
}

QoreModuleCommandContext::~QoreModuleCommandContext() {
}

const QoreModuleCommandContext* QoreModuleCommandContext::get() {
    return qore_module_command_context;
}

QoreModuleCommandContext::Origin QoreModuleCommandContext::getOrigin() const {
    return origin;
}

const QoreProgram* QoreModuleCommandContext::getIssuerProgram() const {
    return issuer;
}

const QoreProgram* QoreModuleCommandContext::getTargetProgram() const {
    return target;
}

QoreModuleCommandRestrictions QoreModuleCommandContext::copy() const {
    return QoreModuleCommandRestrictions(po, sandboxed);
}

//! makes a module command context current on the thread while a handler handles the command
class QoreModuleCommandScope {
public:
    DLLLOCAL QoreModuleCommandScope(const QoreModuleCommandContext& ctx) : previous(qore_module_command_context) {
        qore_module_command_context = &ctx;
    }

    DLLLOCAL ~QoreModuleCommandScope() {
        qore_module_command_context = previous;
    }

    QoreModuleCommandScope(const QoreModuleCommandScope&) = delete;
    QoreModuleCommandScope& operator=(const QoreModuleCommandScope&) = delete;

private:
    const QoreModuleCommandContext* previous;
};

//! returns true if the code running on this thread issues a module command as sandboxed code
/** Code is sandboxed for a module command when it is sandboxed (qore_caller_is_sandboxed()) and no governing sandbox
    trusts it: a sandbox that a host attaches to trusted code only for its interrupts or limits, and that allows
    uncontrolled APIs (QoreSandboxManager::setUncontrolledApiPolicy()), does not make its code sandboxed.  The
    governing sandbox is resolved as for interrupts, through policy barriers and capabilities.  A Program that sandboxed
    code created with no sandbox of its own stays sandboxed, as no governing sandbox trusts it.
*/
static bool qore_command_issuer_is_sandboxed() {
    // the restricted classification of every rule that restricts what code may do (qore#7737)
    return qore_caller_is_restricted();
}

//! returns the restrictions that a command issued by the code running on this thread has, for a module command
/** The restrictions are those of the issuing code with what it inherits from its callers: the effective run-time
    parse options of the current Program and whether it is sandboxed (qore_command_issuer_is_sandboxed()).  They only
    grow within a command that a handler issues itself.  Called before the thread switches to the Program that the
    command applies to.

    @param declared_po the parse options that a compiled program is declared with, for a command that is replayed
    from it, or nullptr
*/
static void qore_get_command_restrictions(QoreParseOptions& po, bool& sandboxed, const QoreParseOptions* declared_po,
        bool replay) {
    sandboxed = qore_command_issuer_is_sandboxed();
    if (replay && qore_module_load_is_library()) {
        // the commands of a library module that is loaded compiled are the library's own: the loader's parse options
        // are not theirs, only what was in force at the directive (see qore_module_load_is_library())
        po = declared_po ? *declared_po : QoreParseOptions();
    } else {
        // a command issued by the code of a library module is judged by the sandbox only, as library module code is
        // everywhere at run time: the parse options of its Program are only what it inherited from the code that
        // loaded it (a %no-filesystem loader), not restrictions of the library
        const QoreProgram* issuing = getProgram();
        po = QoreParseOptions();
        if (!issuing || !qore_program_private::get(*const_cast<QoreProgram*>(issuing))->library_module) {
            po = runtime_get_effective_program_parse_options();
        }
        if (declared_po) {
            po |= *declared_po;
        }
    }
    if (const QoreModuleCommandContext* outer = qore_module_command_context) {
        po |= outer->getParseOptions();
        sandboxed = sandboxed || outer->isSandboxed();
    }
}

//! returns \a po with PO_NO_UNCONTROLLED_APIS if it restricts a class of QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS
//! that \a enforced does not have (qore#7832)
/** A module command handler and a module function refuse an uncontrolled operation by PO_NO_UNCONTROLLED_APIS; an
    issuer restricted from a class that the module's runtime does not enforce is refused it as well.  Allocates
    nothing.
*/
static QoreParseOptions qore_augment_uncontrolled_api_restrictions(const QoreParseOptions& po, int64 enforced,
        int64 sandbox_classes = 0) {
    if ((po.getLo() | sandbox_classes) & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced) {
        return po | QoreParseOptions(PO_NO_UNCONTROLLED_APIS);
    }
    return po;
}

//! returns the restriction classes that the sandboxes that govern the issuing code restrict (qore#7832)
/** Taken in the issuer's context, before the thread switches to the Program that the command applies to; they only
    decide the augmentation with PO_NO_UNCONTROLLED_APIS (qore_augment_uncontrolled_api_restrictions()): a live
    handler does not see them as parse options, as a sandbox's policy is not a restriction of the whole domain.  A
    directive records them as PO_NO_FILESYSTEM / PO_NO_NETWORK with its options, as a compiled program's record keeps
    only options, so the handler of a replay sees them as parse options (stricter, failing closed); no compiled
    program records a directive under a sandbox, as only unsandboxed code compiles a program
*/
static int64 qore_command_sandbox_classes() {
    int64 rv = qore_thread_sandbox_uncontrolled_api_restricted_classes(true);
    // the policy of a Program that a policy governs cannot be resolved: fail closed as
    // qore_sandbox_allows_uncontrolled_apis() does (issue #6942), with every class that a sandbox restricts
    if (qore_thread_sandbox_allows_uncontrolled_apis(true)
            && !qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)) {
        rv |= QDOM_FILESYSTEM | QDOM_NETWORK;
    }
    // a command that a handler issues while it handles a command keeps the classes of the outer command's issuer,
    // whatever the thread's walk finds in the handler's context (the target Program)
    if (const QoreModuleCommandContext* outer = qore_module_command_context) {
        rv |= outer->getSandboxRestrictedClasses();
    }
    return rv;
}

QoreModuleCommandRestrictions QoreModuleCommandRestrictions::getCallerRestrictions() {
    return getCallerRestrictions(0);
}

QoreModuleCommandRestrictions QoreModuleCommandRestrictions::getCallerRestrictions(int64 enforced_domains) {
    QoreParseOptions po;
    bool sandboxed;
    qore_get_command_restrictions(po, sandboxed, nullptr, false);
    // the restriction classes of a governing sandbox count as well (qore#7832)
    return QoreModuleCommandRestrictions(qore_augment_uncontrolled_api_restrictions(po, enforced_domains,
        qore_command_sandbox_classes()), sandboxed);
}

namespace {
//! the restriction classes that the loaded binary modules declared (qore#7832), by feature name
/** Kept apart from the module map, so that QoreModuleEnforcementScope never takes the module manager's mutex, which is
    not recursive and which a thread that creates builtins may hold; only modules that declared classes are recorded,
    and binary modules are never unloaded before the end of the process
*/
struct QoreModuleEnforcementRegistry {
    std::mutex m;
    std::map<std::string, int64> map;
    //! a child of fork() never waits for a thread of its parent that held the lock (qore#9941)
    QoreForkStdMutex fork_handler{m, QFLR_LEAF, "module_enforcement"};
};

// never destroyed: a module can be loaded or its enforcement looked up by code that runs at exit (qore#8450)
QoreNeverDestroyed<QoreModuleEnforcementRegistry> module_enforcement_registry;

QoreModuleEnforcementRegistry& qore_module_enforcement_registry() {
    return module_enforcement_registry.value;
}
}

//! records the declaration of a binary module that has been loaded (qore#7832); without memory the module is not
//! recorded, and a QoreModuleEnforcementScope for it applies 0 (fail closed)
static void qore_module_record_enforced_domains(const char* feature, int64 dom) {
    if (!dom) {
        return;
    }
    QoreModuleEnforcementRegistry& reg = qore_module_enforcement_registry();
    try {
        std::lock_guard<std::mutex> lck(reg.m);
        reg.map[feature] = dom;
    } catch (std::exception&) {
        // std::bad_alloc, or std::system_error from the lock: not recorded (fail closed)
    }
}

int64 qore_module_get_enforced_domains(const char* module_name) {
    if (!module_name) {
        return 0;
    }
    QoreModuleEnforcementRegistry& reg = qore_module_enforcement_registry();
    try {
        // the key is made before the lock is taken
        std::string key(module_name);
        std::lock_guard<std::mutex> lck(reg.m);
        auto i = reg.map.find(key);
        return i == reg.map.end() ? 0 : i->second;
    } catch (std::exception&) {
        // std::bad_alloc, or std::system_error from the lock: nothing declared (fail closed)
        return 0;
    }
}

QoreModuleEnforcementScope::QoreModuleEnforcementScope(const char* module_name, ExceptionSink* xsink)
        : enforced(0), old_enforced(0), old_frame(nullptr), old_context(nullptr), active(false) {
    int64 dom = qore_module_get_enforced_domains(module_name);
    if (!dom && xsink) {
        xsink->raiseException("MODULE-ENFORCEMENT-ERROR", "module '%s' is not a loaded binary module that declared "
            "restriction classes that its runtime enforces", module_name ? module_name : "<null>");
    }
    // a scope that cannot apply a declaration applies 0, also over the default of an enclosing scope (fail closed)
    enforced = dom;
    qore_module_enforcement_push_scope(enforced, old_frame, old_enforced, old_context, active);
}

QoreModuleEnforcementScope::~QoreModuleEnforcementScope() {
    if (active) {
        qore_module_enforcement_pop_scope(old_frame, old_enforced, old_context);
    }
}

int64 QoreModuleEnforcementScope::getEnforcedDomains() const {
    return enforced;
}

void QoreBuiltinModule::issueModuleCmd(const QoreProgramLocation* loc, const QoreString& cmd, ExceptionSink* xsink) {
    // the messages are for the code that issued the command (qore#7507)
    QoreRestrictedMessageScopeHelper msg_scope(qore_caller_no_external_info());
    if (!module_parse_cmd) {
        if (xsink) {
            xsink->raiseException(*loc, "PARSE-COMMAND-ERROR", QoreValue(), "module '%s' loaded from '%s' has not "
                "registered a parse command handler", name.c_str(), qore_msg_path(filename.c_str()).c_str());
        }
        return;
    }

    // if parse exceptions have been disabled, then skip issuing the command
    if (!xsink) {
        return;
    }

    // a module that does not declare that its handler honors the restrictions of the code that issues a command is
    // not given a command from restricted code (issue #5699)
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    // every entry point sets the context; a command that reaches a handler without one is refused (fails closed)
    assert(ctx);
    if (!ctx) {
        xsink->raiseException(*loc, "RUNTIME-COMMAND-ERROR", QoreValue(), "module '%s' loaded from '%s': the module "
            "command has no context that says which code issued it", name.c_str(),
            qore_msg_path(filename.c_str()).c_str());
        return;
    }
    if (!cmd_caller_aware && ctx->isRestricted()) {
        xsink->raiseException(*loc, ctx->getOrigin() == QoreModuleCommandContext::MC_PARSE
            ? "PARSE-COMMAND-ERROR" : "RUNTIME-COMMAND-ERROR", QoreValue(), "module '%s' loaded from '%s' has not "
            "declared that its module commands honor the restrictions of the code that issues them "
            "(QoreModuleInfo::cmd_caller_aware), and the code that issued this command is restricted", name.c_str(),
            qore_msg_path(filename.c_str()).c_str());
        return;
    }

    try {
        module_parse_cmd(cmd, xsink);
    } catch (AbstractException& e) {
        e.convert(xsink);
    }
}

ModuleManager::ModuleManager() {
}

// to add a directory to the module directory search list; a directory added after init() is searched but does not
// hold library code; ignored for code that is not trusted
void ModuleManager::addModuleDir(const char* dir) {
    QMM.addModuleDir(dir);
}

// no longer supported; throws an exception
void ModuleManager::addAutoModuleDir(const char* dir) {
    printd(0, "ModuleManager::addAutoModuleDir() support for auto module directories was removed in 0.8.4\n");
    assert(false);
}

// to add a list of directories to the module directory search list; see addModuleDir()
void ModuleManager::addModuleDirList(const char* strlist) {
    QMM.addModuleDirList(strlist);
}

// no longer supported; throws an exception
void ModuleManager::addAutoModuleDirList(const char* strlist) {
    printd(0, "ModuleManager::addAutoModuleDir() support for auto module directories was removed in 0.8.4\n");
    assert(false);
}

void QoreModuleManager::init(bool se, const char* lib_path) {
    // setup possible user module keys
    QoreModuleDefContext::vset.insert("desc");
    QoreModuleDefContext::vset.insert("version");
    QoreModuleDefContext::vset.insert("author");
    QoreModuleDefContext::vset.insert("url");
    QoreModuleDefContext::vset.insert("license");

    show_errors = se;

    // setup module directory list from QORE_MODULE_DIR (if it hasn't already been manually set up)
    if (moduleDirList.empty()) {
        if (q_env_is_set("QORE_MODULE_DIR_ONLY")) {
            moduleDirList.addDirList(QoreEnvironmentValue("QORE_MODULE_DIR").c_str());
        } else {
            QoreModuleManager::addStandardModulePaths();
        }
    }

    setTrustedModuleDirs();
#ifndef _Q_WINDOWS
    // the build tree of this libqore, for the AOT modules linked into its source tree (qore#7030)
    qore_init_libqore_dir(lib_path);
#endif
}

void QoreModuleManager::setTrustedModuleDirs() {
    assert(trusted_module_dirs.empty());
    for (const std::string& dir : moduleDirList) {
        TrustedModuleDir td;
        if (dir[0] == '/' && !strstr(dir.c_str(), "/../") && !strstr(dir.c_str(), "/./")) {
            size_t len = dir.size();
            while (len > 1 && dir[len - 1] == '/') {
                --len;
            }
            // a name that ends with a "." or ".." component is not used as configured
            if (!(len >= 2 && !dir.compare(len - 2, 2, "/."))
                && !(len >= 3 && !dir.compare(len - 3, 3, "/.."))) {
                td.named = dir.substr(0, len);
            }
        }
        // a relative directory is resolved now, against the current directory of the process when the library is
        // initialized
        std::unique_ptr<char, decltype(&free)> real(realpath(dir.c_str(), nullptr), &free);
        if (real) {
            td.real = real.get();
        }
        if (!td.named.empty() || !td.real.empty()) {
            trusted_module_dirs.push_back(std::move(td));
        }
    }
}

void QoreModuleManager::addModuleDir(const char* dir) {
    // code that a trusted (governed) sandbox governs is trusted (qore#7737)
    if (qore_caller_is_restricted_or_untrusted()) {
        printd(0, "QoreModuleManager::addModuleDir() '%s': ignored: the caller is sandboxed or restricted\n", dir);
        return;
    }
    AutoLocker al(mutex);
    moduleDirList.push_back(dir);
    qore_clear_module_load_fail_cache();
}

void QoreModuleManager::addModuleDirList(const char* strlist) {
    // code that a trusted (governed) sandbox governs is trusted (qore#7737)
    if (qore_caller_is_restricted_or_untrusted()) {
        printd(0, "QoreModuleManager::addModuleDirList() '%s': ignored: the caller is sandboxed or restricted\n",
            strlist);
        return;
    }
    AutoLocker al(mutex);
    moduleDirList.addDirList(strlist);
    qore_clear_module_load_fail_cache();
}

bool QoreModuleManager::mayChangeModulePath(const QoreProgram* pgm) {
    // the source of a library module, whoever loads it first: the directory it adds is searched but holds no library
    // code (see isTrustedModulePath())
    if (pgm && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module) {
        return true;
    }
    // code that a trusted (governed) sandbox governs is trusted (qore#7737)
    if (qore_caller_is_restricted_or_untrusted()) {
        return false;
    }
    if (!pgm) {
        return true;
    }
    const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    if (!!(pgm->getParseOptions() & restricting)) {
        return false;
    }
    // also a Program that restricted code created, which has no manager of its own; not a Program that a trusted
    // (governed) sandbox governs (qore#7737)
    return !qore_program_is_restricted(pgm);
}

/* this internal helper function solves an issue with modules
   on MS Windows (or maybe macOS later).

   The problem with Windows is that we are distributing zip
   files which can be extracted anywhere. But these binaries
   had hardcoded paths for modules (/z/something/something or
   C:/msys64/home/pvanek/src/qore/RELEASE/share/qore-modules
   for example). These hardcoded paths are fine on Linux because
   the language should be distributed in a form of system packages
   (rpm, deb). But on Windows the user decides where to put
   (extract) the zip archive content. It can be anywhere.

   Of course there is QORE_MODULE_DIR env variable. But it
   requires logout/login on Windows to be in action. Also
   user has to set 4 paths there. And unfortunately 2 of
   them must contain qore version in the path. So it
   required to change env variable (and re-login) after any
   qore upgrade. It was annoying.

   So for now - if there is MODULES_RELATIVE_PATH defined
   from cmake (WIN builds only for now) the location of
   module(s) is constructed from the location of qore binary.
 */
#ifdef MODULES_RELATIVE_PATH
#ifdef _Q_WINDOWS
#include <windows.h>
#endif
#endif
std::string module_dir_prefix(const char * path) {
#ifdef MODULES_RELATIVE_PATH
#ifdef _Q_WINDOWS
    // get windows qore.exe binary
    // Full path may be longer than MAX_PATH
    // Let's expand it until it fits
    std::vector<char> buff;
    DWORD copied = 0;
    do {
        buff.resize(buff.size() + MAX_PATH);
        copied = GetModuleFileName(0, &buff.at(0), buff.size());
    } while (copied >= buff.size());

    buff.resize(copied);
    std::string prefix_path(buff.data(), buff.size());
    size_t found_pos = prefix_path.rfind('\\');

    return prefix_path.substr(0, found_pos).append("/../").append(path);
#else // _Q_WINDOWS
#warning MODULES_RELATIVE_PATH has been set but the operating system is not supported yet
#endif
#else // MODULES_RELATIVE_PATH
    return path;
#endif // MODULES_RELATIVE_PATH
}

void QoreModuleManager::addStandardModulePaths() {
   moduleDirList.addDirList(QoreEnvironmentValue("QORE_MODULE_DIR").c_str());

   // append version-specific binary/AOT module directory
   if (strcmp(qore_module_ver_dir, qore_user_module_ver_dir))
      moduleDirList.push_back(module_dir_prefix(qore_module_ver_dir));

   // append version-specific user module source directory
   moduleDirList.push_back(module_dir_prefix(qore_user_module_ver_dir));

   // append qore module directory
   if (strcmp(qore_module_dir, qore_user_module_dir))
      moduleDirList.push_back(module_dir_prefix(qore_module_dir));

   // append user-module source directory
   moduleDirList.push_back(module_dir_prefix(qore_user_module_dir));
   qore_clear_module_load_fail_cache();
}

void ModuleManager::addStandardModulePaths() {
   QMM.addStandardModulePaths();
}

int ModuleManager::runTimeLoadModule(const char* name, ExceptionSink* xsink) {
    assert(name);
    assert(xsink);
    return QMM.runTimeLoadModule(*xsink, *xsink, name, getProgram());
}

int ModuleManager::runTimeLoadModule(const char* name, QoreProgram* pgm, ExceptionSink* xsink) {
    assert(name);
    assert(xsink);
    return QMM.runTimeLoadModule(*xsink, *xsink, name, pgm);
}

int ModuleManager::runTimeLoadModule(ExceptionSink* xsink, const char* name, QoreProgram* pgm,
        qore_binary_module_desc_t mod_desc_func) {
    assert(name);
    assert(xsink);
    return QMM.runTimeLoadModule(*xsink, *xsink, name, pgm, nullptr, QMLO_NONE, QP_WARN_MODULES, false, mod_desc_func);
}

static const char* get_feature_from_path(QoreString& tmp);

int QoreModuleManager::runTimeLoadModule(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
        QoreProgram* pgm, QoreProgram* mpgm, unsigned load_opt, int warning_mask, bool reexport,
        qore_binary_module_desc_t mod_desc_func) {
    // a Program container for the module is owned by this call; it is released when the module is not loaded into it
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);

    // lock-free fast path: check committedFeatureList using only featureLock(read); this allows full
    // concurrency for the common case where the module is already loaded — no serialization on plock.
    // committedFeatureList is only populated AFTER namespace changes are committed in addToProgramImpl(),
    // so a hit here guarantees the module's types are fully available in this program.  Not for the Program of a
    // library module: whether a module that it has may be used is decided under the module manager mutex (see
    // mayUseTenantModule()), whoever calls
    const bool library_target = pgm && qore_program_private::get(*pgm)->library_module;
    if (pgm && !load_opt && !library_target) {
        QoreString tmp;
        const char* feat_name = name;
        if (strchrs(name, "./\\")) {
            tmp = name;
            feat_name = get_feature_from_path(tmp);
        }
        if (qore_program_private::get(*pgm)->hasCommittedFeature(feat_name)) {
            return 0;
        }
    }

    // released after the locks below
    QoreModuleLoadDroppedExceptions dropped;

    // AOT module application can execute initializers that resolve committed
    // methods in another Program and therefore take that Program's parse lock.
    // Serialize cold runtime module loading before taking the target Program's
    // parse lock so every participating thread observes the same lock order:
    // AOT initialization, then Program parsing.  The committed-feature fast
    // path above remains lock-free.
    QoreModuleLoadLockHelper aot_init_al;

    // the module is loaded for the caller, also when it is loaded into another Program (Program::loadModule()): the
    // switch to that Program below must not hide a sandboxed caller from the checks of the load and from the code
    // that the load runs (issue #5659)
    QoreCallerSandboxHelper caller_sandbox(pgm, &xsink);
    if (xsink) {
        return -1;
    }

    // slow path: grab the exclusive parse lock for actual module loading
    ProgramRuntimeParseContextHelper pah(&xsink, pgm);
    if (xsink) {
        return -1;
    }

    // double-check under parse lock using hasFeature() (which includes not-yet-committed features);
    // this catches the case where another thread is in the middle of addToProgramImpl() — the feature
    // is registered (for duplicate detection per issue #3592) but namespace changes aren't committed yet
    if (pgm && !load_opt && !library_target) {
        QoreString tmp;
        const char* feat_name = name;
        if (strchrs(name, "./\\")) {
            tmp = name;
            feat_name = get_feature_from_path(tmp);
        }
        if (qore_program_private::get(*pgm)->hasFeature(feat_name)) {
            return 0;
        }
    }

    // the warnings of the module loader for the modules loaded with this one are reported to the caller (see
    // qore_report_module_load_warning())
    QoreModuleLoadWarningFrameHelper mlwfh(&wsink == &xsink ? nullptr : &wsink, warning_mask);
    OptLocker ol(&mutex);
    loadModuleIntern(xsink, wsink, name, pgm, reexport, MOD_OP_NONE, 0, 0, pholder.release(), load_opt, warning_mask,
        mod_desc_func);
    return xsink ? -1 : 0;
}

int QoreModuleManager::loadProviderModule(ExceptionSink& xsink, const char* name, QoreProgram* path_pgm) {
    assert(name);
    QoreModuleLoadDroppedExceptions dropped;
    QoreModuleLoadLockHelper aot_init_al;
    OptLocker ol(&mutex);
    loadModuleIntern(xsink, xsink, name, nullptr, false, MOD_OP_NONE, nullptr, nullptr, nullptr,
        QMLO_NONE, QP_WARN_MODULES, nullptr, path_pgm);
    return xsink ? -1 : 0;
}

void QoreModuleManager::loadModuleForReexport(ExceptionSink& xsink, const char* name, QoreProgram* pgm) {
    QoreModuleLoadDroppedExceptions dropped;
    OptLocker ol(&mutex);
    loadModuleIntern(xsink, xsink, name, pgm);
}

// the mask of the masked module load in progress in this thread, if any; see QoreModuleManager::runTimeLoadModuleMasked()
static thread_local const QoreModuleParseOptionMask* thread_load_po_mask = nullptr;

//! Returns true if a message about a load of a module into \a pgm must not say what other code loaded (qore#9004)
/** What the code of other Programs loaded, from where, and whether a sandbox governs it, is not told to the code of a
    sandboxed Program, nor to the sandboxed code that a load serves, also where a library module that it loads requires
    the module (see qore_module_init_for_sandboxed_code()), or where library module code makes the load for it: the
    exception can reach the sandboxed code.  Code that has only restrictive parse options gets the whole message
*/
static bool module_msg_hides_other_loads(const QoreProgram* pgm) {
    return qore_program_is_sandboxed(pgm) || qore_module_init_for_sandboxed_code() || qore_caller_is_sandboxed();
}

//! Raises the exception for a module that code that is not trusted loaded, which \a pgm must not use (issue #5986)
static void module_raise_tenant_module_refused(ExceptionSink& xsink, const QoreAbstractModule& mi, const char* name,
        const QoreProgram* pgm) {
    if (module_msg_hides_other_loads(pgm)) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot use module '%s': it is not "
            "available to this code", name);
        return;
    }
    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot use module '%s' (%s): it was "
        "loaded %s by code that a sandbox governs or whose functional domains are "
        "restricted, and cannot be used by other code, nor by code with another sandbox", name,
        qore_msg_path(mi.getFileName()).c_str(), QMM.isTrustedModulePath(mi.getFileName())
            ? "from a file of the module path that the module search does not load for this name"
            : "from outside the module path");
}

// Check both when recording a failure and when reporting it. A masked load also covers its dependencies.
static bool module_init_detail_allowed(const QoreAbstractModule& mi) {
    return !qore_msg_restricted() && !thread_load_po_mask && !mi.isTenantChosen()
        && mi.getParseOptionMask().empty() && QMM.getParseOptionMask().empty();
}

// Copy only string fields, without calling user code or letting a conversion error change the original exception.
static std::string module_init_text(QoreValue value, size_t limit) {
    if (value.getType() != NT_STRING) {
        return {};
    }
    ExceptionSink tmp;
    QoreStringValueHelper text(value, QCS_UTF8, &tmp);
    if (!text || tmp) {
        tmp.clear();
        return {};
    }
    if (text->length() <= limit) {
        return text->c_str();
    }
    std::unique_ptr<QoreString> prefix(text->substr(0, limit, &tmp));
    if (!prefix || tmp) {
        tmp.clear();
        return {};
    }
    return std::string(prefix->c_str()) + "...";
}

bool qore_load_has_restrictions(const QoreParseOptions& po) {
    // the in-module domain only marks the Programs of modules
    const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(QDOM_IN_MODULE);
    return !!(po & restricting) || qore_caller_is_restricted_or_untrusted();
}

void QoreAbstractModule::setInitFailed(ExceptionSink& xsink) {
    // Called before registration for a source module and under the module manager mutex for an AOT module.
    if (isInitFailed()) {
        return;
    }
    qore_program_id_t origin = 0;
    if (xsink.isException() && module_init_detail_allowed(*this) && !qore_exception_sandboxed_origin(xsink, origin)) {
        init_failure_detail = module_init_text(xsink.getExceptionErr(), 64);
        std::string desc = module_init_text(xsink.getExceptionDesc(), 200);
        if (!desc.empty()) {
            if (!init_failure_detail.empty()) {
                init_failure_detail += ": ";
            }
            init_failure_detail += desc;
        }
        init_failure_host_origin = qore_exception_host_origin(xsink);
    }
    // the options that the initialization ran with are those of the module's Program: they include those that the
    // module took from the code that loaded it and from a mask
    const QoreProgram* pgm = getModuleProgram();
    init_failure_restricted = qore_load_has_restrictions(pgm ? qore_program_private::getSharedParseOptions(*pgm)
        : QoreParseOptions());
    init_failed = true;
}

// A failed init leaves the module registered to keep its declarations alive. Neither a file load nor
// a static AOT registration may merge its namespace again (qore#9248).
void QoreAbstractModule::reportInitFailure(ExceptionSink& xsink, const char* name) const {
    module_load_last_init_failed = true;
    if (module_msg_hides_other_loads(nullptr)) {
        // the attempt can be that of other code (qore#9004)
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name),
            "module '%s' cannot be loaded because its initialization failed", name);
        return;
    }
    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name),
        "module '%s' cannot be loaded because its initialization failed on a prior attempt", name);
    if (!init_failure_detail.empty() && module_init_detail_allowed(*this)) {
        QoreString text(": ", QCS_UTF8);
        text.concat(init_failure_detail.c_str());
        qore_exception_sink_ops(xsink).appendLastDescription(text);
        qore_set_last_exception_host_origin(xsink, init_failure_host_origin);
    }
}

//! Refuses a module that was compiled into the executable that this process runs
/** The declarations of such a module are in the executable's Program, not in a module: a module loaded from its file,
    or linked into the process, would be a second copy, with static variables and classes of its own

    @return 0 if the module can be loaded, -1 if not (an exception was raised)
*/
static int check_contained_module(ExceptionSink& xsink, const char* name) {
    if (!qore_aot_module_contained(name)) {
        return 0;
    }
    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s' cannot be loaded: it was "
        "compiled into the executable, and the process would have two copies of it; replace or remove the module that "
        "requires it, or have the executable compiled again with module '%s' in a module directory and required by its "
        "name", name, name);
    return -1;
}

int QoreModuleManager::registerAOTStaticModuleIntern(ExceptionSink& xsink, QoreProgram* tpgm,
        qore_binary_module_desc_t desc_fn, const char* path, const QoreAOTModuleFileInfo& aot_info) {
    // the messages of the registration are built for the code that it is made for (qore#7507)
    QoreRestrictedMessageScopeHelper msg_scope(qore_caller_no_external_info(tpgm));
    // Populate mod_info up front so the feature name is known before taking the
    // parse lock / module manager mutex.  The info hash is captured here and
    // re-assigned to mod_info.info before handing off to loadBinaryModuleFromDesc,
    // which owns it from there.
    QoreModuleInfo mod_info;
    desc_fn(mod_info);
    if (mod_info.name.empty()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
            "AOT static module at '%s': no feature name present in module descriptor", qore_msg_path(path).c_str());
        if (mod_info.info) {
            mod_info.info->deref(&xsink);
        }
        return -1;
    }
    // take ownership of the info hash across the fast-path / already-loaded checks;
    // loadBinaryModuleFromDesc will re-take it from mod_info.info when we get there
    ReferenceHolder<QoreHashNode> info_holder(mod_info.info, &xsink);
    mod_info.info = nullptr;

    const std::string feature_str(mod_info.name.c_str(), mod_info.name.size());
    const char* feature = feature_str.c_str();

    // a module compiled against other builtin API metadata is out of date, as when it is loaded from a file (see
    // loadBinaryModuleFromPath()); a statically registered module has no source to load instead (qore#7183)
    if (aot_info.builtin_api_identity != qore_builtin_api_identity) {
        xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(path), "AOT static module '%s' for feature "
            "'%s' was compiled against other builtin API metadata (builtin API identity '%s') than this Qore library "
            "has ('%s'); rebuild the program with the qcc of this Qore installation", qore_msg_path(path).c_str(),
            feature, aot_info.builtin_api_identity.c_str(), qore_builtin_api_identity);
        return -1;
    }

    // lock-free fast path: module already committed to this program?
    if (qore_program_private::get(*tpgm)->hasCommittedFeature(feature)) {
        return 0;
    }

    // released after the locks below
    QoreModuleLoadDroppedExceptions dropped;

    // Match runTimeLoadModule()'s AOT-before-Program lock order.  This path is
    // AOT-specific and can otherwise participate in the same cross-Program
    // initializer deadlock.
    QoreModuleLoadLockHelper aot_init_al;
    // see runTimeLoadModule()
    QoreCallerSandboxHelper caller_sandbox(tpgm, &xsink);
    if (xsink) {
        return -1;
    }
    ProgramRuntimeParseContextHelper pah(&xsink, tpgm);
    if (xsink) {
        return -1;
    }

    // double-check under parse lock (matches runTimeLoadModule's race-window guard)
    if (qore_program_private::get(*tpgm)->hasFeature(feature)) {
        return 0;
    }

    // as in loadModuleIntern(): the registration initializes the module or merges it into tpgm (a module already
    // registered by another Program), which need stack as a module load does
    if (qore_module_load_check_stack(xsink)) {
        return -1;
    }

    OptLocker ol(&mutex);

    QoreAbstractModule* mi;
    while (true) {
        // as for a file load (see loadModuleIntern()): wait for a load of the module in another thread; one in
        // progress in this thread is tolerated
        if (int rc = waitForModuleLoad(feature, tpgm, xsink)) {
            return rc < 0 ? -1 : 0;
        }

        // see if the module is already registered with QMM; if so skip the init path
        // and just stitch it into the target program
        mi = findModuleUnlocked(feature);
        // as for a file load (see loadModuleIntern()): a module that code that is not trusted chose is used only by
        // code with the same sandbox, and not by other code (issue #5986)
        if (mi && mi->isTenantChosen() && !mayUseTenantModule(*mi, tpgm)) {
            module_load_last_policy_refused = true;
            module_raise_tenant_module_refused(xsink, *mi, feature, tpgm);
            return -1;
        }
        if (mi && mi->isInitFailed()) {
            mi->reportInitFailure(xsink, feature);
            return -1;
        }
        if (mi) {
            break;
        }

        if (check_contained_module(xsink, feature)) {
            return -1;
        }

        // a statically linked module is not library code: its code is linked into the program, not loaded from the
        // process-wide module path, whatever path label it was given.  It is checked as a file load of the module
        // from outside the module path (see loadBinaryModuleFromPath()), for the code that calls the registration
        // (the code running in this thread; QoreCallerSandboxHelper keeps it the caller when the module is
        // registered into another Program): when that code is not trusted, the module cannot have the name of a
        // library module, and it is recorded as chosen by that code otherwise (issue #5986)
        bool tenant_chosen;
        QoreSandboxManager* owner;
        qore_program_id_t owner_pgm_id;
        if (checkShadowingLoad(xsink, path, feature, false, tenant_chosen, owner, owner_pgm_id)) {
            return -1;
        }
        // what was decided for the module, until it is registered: the frame lasts through loadBinaryModuleFromDesc(),
        // so the one decision that it is not library code is what addModule() records on the module and what its
        // initialization (qore_aot_module_init_v3()) gives its Program the sandbox by (inheritAOTModuleSandbox())
        // (issues #5913, #5986); takes over the reference of owner
        QoreModuleLoadFrameHelper load_frame(feature, false, tenant_chosen, owner, owner_pgm_id);
        // as for a file load (see loadBinaryModuleFromPath()): registered while library code that code that is not
        // trusted loaded is initialized, the module is governed by the sandbox of that code, not initialized as
        // library code
        QoreModuleInitSandboxBarrierHelper init_barrier(false);
        if (init_barrier.failed()) {
            xsink.outOfMemory();
            return -1;
        }
        // tag any namespaces created by the module's init callback with the module name; only while the module is
        // loaded, as in loadBinaryModuleFromPath(): a module that is already registered is attached to tpgm in the
        // context of the caller, as by a load of a loaded feature (loadModuleIntern()); in its own context, a source
        // module would be recorded as requiring itself (issue #5986)
        QoreModuleNameContextHelper mnch(feature);

        // the metadata record linked with the module: as for a .qmod (see loadBinaryModuleFromPath()), the module
        // must be the one it describes, an optional module it was compiled without must not be available now, and its
        // dependencies are found with its own module path directives
        std::unique_ptr<QoreModulePathScope> path_scope;
        if (aot_info.module_name != feature) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path), "the AOT module metadata "
                "linked with module '%s' identifies feature '%s'", feature, aot_info.module_name.c_str());
            return -1;
        }
        // unlike for a .qmod (loadBinaryModuleFromPath() ends the scope before the module is mapped), the scope
        // lasts through loadBinaryModuleFromDesc(), which loads the dependencies and runs the module's
        // initialization: the initialization creates the module's own Program with its own directories first and
        // then the lists of tpgm, which include them now (inheritAOTModulePathLists() skips a directory it already
        // has), so its Program gets the same lists in the same order as without the scope; and a module that the
        // initialization loads uses that Program, not tpgm, so the scope does not apply to it
        // a statically linked module is not library code: its directories are the choice of code that is not trusted
        // that registers it, or of a restricted target Program, as for a file load (qore#7908)
        if (!aot_info.prepended_module_paths.empty() || !aot_info.appended_module_paths.empty()) {
            const bool tenant_dirs = qore_caller_or_switch_target_is_untrusted_module_loader()
                || qore_program_code_is_untrusted(tpgm);
            path_scope = std::make_unique<QoreModulePathScope>(tpgm, aot_info.prepended_module_paths,
                aot_info.appended_module_paths, tenant_dirs);
        }
        std::string available;
        const bool stale = !aot_info.unavailable_optional_modules.empty()
            && findAvailableOptionalModule(xsink, aot_info.unavailable_optional_modules, tpgm, available);
        if (xsink) {
            return -1;
        }
        // the search releases the lock while it loads a module; it stays held from here until the name of this module
        // is reserved by loadBinaryModuleFromDesc()
        if (isNameTaken(feature)) {
            continue;
        }
        if (stale) {
            // a statically linked module has no source module to load instead: it is used, and the missing
            // functionality is always reported, as for a .qmod without its source
            qore_report_module_load_warning(xsink, nullptr, QP_WARN_MODULES, true, "BINARY-MODULE-STALE",
                feature, new QoreStringNodeMaker("AOT module '%s' linked into this program was compiled when "
                "optional module '%s' was not available, but it is available now; the module is used without the "
                "functionality that requires the optional module; rebuild the program", feature,
                available.c_str()));
            if (xsink) {
                return -1;
            }
        }
        // restore info hash for the descriptor handoff
        mod_info.info = info_holder.release();
        // the dependencies are searched with the Program of the scope, whose directories, and whether they are the
        // choice of code that is not trusted, the search takes by that Program (qore#7908)
        assert(!path_scope || path_scope->program() == tpgm);
        // the dependencies are loaded with the restrictions that the module's code gives them (qore#6406)
        mi = loadBinaryModuleFromDesc(xsink, nullptr, mod_info, path, feature, false,
            nullptr, tpgm, QMLO_NONE, nullptr, &aot_info.dependency_restrictions);
        if (!mi || xsink) {
            return -1;
        }
        break;
    }

    // mirror qore_check_load_module_intern: attach child modules declared with %try-child-module, then
    // merge the module's namespace into tpgm
    if (queueChildModules(*mi, xsink, xsink, QP_WARN_MODULES)) {
        return -1;
    }

    {
        AutoUnlocker au(&mutex);
        mi->addToProgram(tpgm, xsink);
    }
    return xsink ? -1 : 0;
}

static const char* get_op_string(mod_op_e op) {
    if (op == MOD_OP_LT) return "<";
    if (op == MOD_OP_LE) return "<=";
    if (op == MOD_OP_EQ) return "=";
    if (op == MOD_OP_GE) return ">=";
    assert(op == MOD_OP_GT);
    return ">";
}

#define MVC_FAIL     0
#define MVC_OK       1
#define MVC_FINAL_OK 2
int check_component(mod_op_e op, int mod_ver, int req_ver, bool last) {
    // "promote" operator if not comparing last element
    if (!last) {
        if (op == MOD_OP_LT) op = MOD_OP_LE;
        else if (op == MOD_OP_GT) op = MOD_OP_GE;
    }
    //printd(5, "check_component(%d %s %d)\n", mod_ver, get_op_string(op), req_ver);
    if (op == MOD_OP_LT)
        return mod_ver < req_ver ? MVC_FINAL_OK : MVC_FAIL;
    if (op == MOD_OP_LE)
        return mod_ver < req_ver ? MVC_FINAL_OK : (mod_ver == req_ver ? MVC_OK : MVC_FAIL);
    if (op == MOD_OP_EQ)
        return mod_ver == req_ver ? MVC_OK : MVC_FAIL;
    if (op == MOD_OP_GE)
        return mod_ver > req_ver ? MVC_FINAL_OK : (mod_ver == req_ver ? MVC_OK : MVC_FAIL);
    assert(op == MOD_OP_GT);
    return mod_ver > req_ver ? MVC_FINAL_OK : MVC_FAIL;
}

// issue #2834: add context to exception description if possible
static void try_add_module_context(QoreStringNode* desc) {
    const char* mod = get_module_context_name();
    if (mod) {
        QoreStringMaker str("while loading module '%s': ", mod);
        desc->prepend(str.c_str(), str.size());
    }
}

static int check_qore_version(const char* name, mod_op_e op, version_list_t& version, ExceptionSink& xsink) {
    unsigned max = version.size() > 4 ? version.size() : 4;
    for (unsigned i = 0; i < max; ++i) {
        int mv = (!i ? QORE_VERSION_MAJOR :
                    (i == 1 ? QORE_VERSION_MINOR :
                    (i == 2 ? QORE_VERSION_SUB :
                    (i == 3 ? QORE_VERSION_PATCH : 0))));
        int rv = (i >= version.size() ? 0 : version[i]);
        int res = check_component(op, mv, rv, i == (max - 1));
        if (res == MVC_FAIL) {
            QoreStringNode* desc = new QoreStringNodeMaker("feature '%s' is built in, but the following version requirement is not satisfied: Qore library %s %s %s", name, QORE_VERSION, get_op_string(op), *version);
            try_add_module_context(desc);
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), desc);
            return -1;
        }
        if (res == MVC_FINAL_OK)
            break;
    }
    return 0;
}

static void check_module_version(QoreAbstractModule* mi, mod_op_e op, version_list_t& version, ExceptionSink& xsink) {
    unsigned max = version.size() > mi->version_list.size() ? version.size() : mi->version_list.size();
    //printd(5, "check_module_version(%s %s %s) max=%d vs=%d ms=%d\n", mi->getVersion(), get_op_string(op), version->getString(), max, version->size(), mi->version_list.size());
    for (unsigned i = 0; i < max; ++i) {
        int mv = (i >= mi->version_list.size() ? 0 : mi->version_list[i]);
        int rv = (i >= version.size() ? 0 : version[i]);
        int res = check_component(op, mv, rv, i == (max - 1));
        if (res == MVC_FAIL) {
            QoreStringNode* desc = new QoreStringNodeMaker("loaded module '%s' does not satisfy the following requirement: %s %s %s", mi->getName(), mi->getVersion(), get_op_string(op), *version);
            try_add_module_context(desc);
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(mi->getName()), desc);
            return;
        }
        if (res == MVC_FINAL_OK)
            break;
    }
}

static int qore_check_load_module_intern(QoreAbstractModule* mi, mod_op_e op, version_list_t* version,
        QoreProgram* pgm, ExceptionSink& xsink, ExceptionSink& wsink, int warning_mask,
        QoreThreadLock* unlock_lock = nullptr) {
    if (xsink) {
        return -1;
    }

    assert(mi);
    // check version if necessary
    if (version) {
        check_module_version(mi, op, *version, xsink);
        if (xsink) {
            return -1;
        }
    }

    // attach any child modules declared with %try-child-module before the module is applied to the
    // requesting Program, so that the extensions a caller can see are complete as soon as the module is
    // available to it
    if (QMM.queueChildModules(*mi, xsink, wsink, warning_mask)) {
        return -1;
    }

    if (pgm) {
        // Module namespace init can execute Qore code (especially for AOT user
        // modules represented as binary modules).  Keep the global module map
        // serialized for lookup/registration, but do not hold it while applying
        // the module to a Program; init code may legitimately inspect or load
        // modules and the mutex is intentionally non-recursive.
        AutoUnlocker au(unlock_lock);
        mi->addToProgram(pgm, xsink);
        if (xsink) {
            return -1;
        }
    }
    return 0;
}

void QoreModuleManager::getUniqueName(QoreString& nname, const char* name, const char* prefix) {
    int ver = 1;
    while (true) {
        nname.sprintf("!!%s-%s-%d", prefix, name, ver++);
        if (!findModuleUnlocked(nname.c_str()))
            break;
        nname.clear();
    }
}

void QoreModuleManager::renamePrivateModule(QoreAbstractModule& mi) {
    assert(mi.isPrivate());
    QoreString orig_name(mi.getName());
    QoreString nname;
    getUniqueName(nname, mi.getName(), "private");
    mi.rename(nname);
    mi.setOrigName(orig_name.c_str());
}

void QoreModuleManager::reinjectModule(QoreAbstractModule* mi) {
    // handle reinjections here
    QoreString nname;
    getUniqueName(nname, mi->getName(), "orig-");
    module_map_t::iterator i = map.find(mi->getName());
    assert(i != map.end());
    map.erase(i);
    mi->rename(nname);
    addModule(mi);
}

void QoreModuleManager::addFailedReplacement(QoreAbstractModule* failed, QoreAbstractModule* mi) {
    assert(map.find(failed->getName()) != map.end() && map.find(failed->getName())->second == mi);
    QoreString orig_name(failed->getName());
    QoreString nname;
    getUniqueName(nname, failed->getName(), "failed");
    failed->rename(nname);
    failed->setOrigName(orig_name.c_str());
    failed->setPrivate();
    addModule(failed);
    // after the versions that the version in use replaced
    while (mi->getNext()) {
        mi = mi->getNext();
    }
    mi->setLink(failed);
}

//! Replaces the path of a module file with the name of the module's feature
/** The feature ends at the first \c '-' or \c '.' of the file name: <name>.qm, <name>.qmod,
    <name>-api-<major>.<minor>.qmod and the optional-module variants <name>.without-<name>[-<name>...].qmod (qore#7005)
*/
static const char* get_feature_from_path(QoreString& tmp) {
    char* buf = q_basename(tmp.c_str());
    size_t len = strlen(buf);
    tmp.set(buf, len, len + 1, QCS_DEFAULT);
    size_t i = strcspn(tmp.c_str(), "-.");
    if (i && i < len) {
        tmp.terminate(i);
    }
    return tmp.c_str();
}

namespace {
//! Frees a glob() result
class QoreGlobHolder {
public:
    QoreGlobHolder() {
        memset(&buf, 0, sizeof buf);
    }
    ~QoreGlobHolder() {
        globfree(&buf);
    }
    QoreGlobHolder(const QoreGlobHolder&) = delete;
    QoreGlobHolder& operator=(const QoreGlobHolder&) = delete;

    glob_t buf;
};
}

//! Appends the binary modules of a feature built for an unsupported module API to a "not found" error description
/** A binary module file is named <name>-api-<major>.<minor>.qmod, and a feature is looked up only with the module APIs
    that this library supports (qore_mod_api_list), so a module built for another module API (ex: with the headers of
    an earlier Qore) is not found by its feature name; this tells the user which file was found and that it must be
    rebuilt.  The module API is taken from the file name: the module is not loaded.

    @param desc the error description to append to
    @param search_paths the module directories that the feature was looked up in
    @param name the feature name
    @param file_name_only name each file without its directory, for code restricted from external information
*/
static void qore_append_unsupported_api_modules(QoreString& desc, const std::vector<const std::string*>& search_paths,
        const char* name, bool file_name_only = false) {
    std::string prefix = std::string(name) + "-api-";
    for (const std::string* dir : search_paths) {
        // the flat and split module forms, as searched by the loader
        for (const char* sub : {"", name}) {
            std::string pattern = *dir;
            if (*sub) {
                pattern += QORE_DIR_SEP_STR;
                pattern += sub;
            }
            pattern += QORE_DIR_SEP_STR;
            pattern += prefix;
            pattern += "*.qmod";
            QoreGlobHolder g;
            if (glob(pattern.c_str(), 0, nullptr, &g.buf)) {
                continue;
            }
            for (size_t i = 0; i < g.buf.gl_pathc; ++i) {
                const char* path = g.buf.gl_pathv[i];
                const char* base = strrchr(path, QORE_DIR_SEP);
                base = base ? base + 1 : path;
                if (strncmp(base, prefix.c_str(), prefix.size())) {
                    continue;
                }
                // the rest must be exactly <major>.<minor>.qmod
                const char* ver = base + prefix.size();
                // a number of 1 to 9 decimal digits: no sign, no space, no overflow
                auto parse_num = [] (const char*& p, unsigned& n) -> bool {
                    n = 0;
                    const char* start = p;
                    while (qore_isdigit(*p)) {
                        if (p - start == 9) {
                            return false;
                        }
                        n = n * 10 + (*p - '0');
                        ++p;
                    }
                    return p != start;
                };
                unsigned major, minor;
                if (!parse_num(ver, major) || *ver++ != '.' || !parse_num(ver, minor) || strcmp(ver, ".qmod")) {
                    continue;
                }
                bool supported = false;
                for (unsigned ai = 0; ai < qore_mod_api_list_len; ++ai) {
                    if (qore_mod_api_list[ai].major == major && qore_mod_api_list[ai].minor == minor) {
                        supported = true;
                        break;
                    }
                }
                if (supported) {
                    continue;
                }
                desc.sprintf("; found '%s' built for module API %u.%u: rebuild it for module API %d.%d",
                    qore_msg_text(file_name_only ? base : path).c_str(), major, minor, QORE_MODULE_API_MAJOR,
                    QORE_MODULE_API_MINOR);
            }
        }
    }
}

//! Returns the name that the module search appended to \a dir to make \a path (qore#7319)
/** \a path must be \a dir followed by a directory separator and the name; returns an empty string otherwise, which
    is never library code (see QoreModuleManager::isTrustedModulePath())
*/
static std::string qore_module_found_rel(const QoreString& path, const std::string& dir) {
    size_t len = dir.size();
    if (path.size() <= len + 1 || strncmp(path.c_str(), dir.c_str(), len) || path.c_str()[len] != QORE_DIR_SEP) {
        assert(false);
        return std::string();
    }
    return std::string(path.c_str() + len + 1, path.size() - len - 1);
}

QoreAbstractModule* QoreModuleManager::loadModuleIntern(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
        QoreProgram* pgm, bool reexport, mod_op_e op, version_list_t* version, const char* src, QoreProgram* mpgm,
        unsigned load_opt, int warning_mask, qore_binary_module_desc_t mod_desc_func, QoreProgram* path_pgm,
        bool* not_found) {
    QoreModuleLoadFailCacheScope fail_cache_scope;

    bool had_exc = (bool)xsink;
    QoreProgram* ctx_pgm = pgm ? pgm : path_pgm;
    QoreParseOptions dep_restrictions;
    int64 relief_dom = 0;
    // unchanged when this load ends: the masks of nested loads end with them.  A change of the process's mask clears
    // the cache (setParseOptionMask())
    const QoreModuleParseOptionMask* load_po_mask = nullptr;
    get_module_load_fail_thread_modifiers(ctx_pgm, dep_restrictions, relief_dom, load_po_mask);

    // A load with no target or path Program (ctx_pgm is null) is not cached: its search (the module path lists,
    // including the QoreModulePathScope entries registered for no Program, the tenant and staleness checks, the
    // Program passed to the loaders) uses ctx_pgm itself, while the loaders inherit options, reexports and module
    // paths from getProgram().  No key describes both: one built from getProgram() is also the key of a load whose
    // path Program is getProgram(), which searches other directories (qore#8988 fu9)
    bool cacheable = !had_exc && !src && !mpgm && !mod_desc_func && ctx_pgm
        && !(load_opt & (QMLO_INJECT | QMLO_REINJECT))
        && (strchrs(name, "./\\") || strcmp(name, "qore") != 0);

    auto build_fail_key = [&]() -> ModuleLoadFailKey {
        ModuleLoadFailKey fail_key;
        fail_key.spec = name;
        // every field that describes the Program, and the relief of the AOT dependency load (relief_dom, from
        // get_module_load_fail_thread_modifiers() with ctx_pgm), is that of ctx_pgm, which the search and the loaders
        // use; cacheable implies ctx_pgm (qore#8988 fu9)
        assert(ctx_pgm);
        if (strchrs(name, "./\\") && !q_absolute_path(name)) {
            if (ctx_pgm) {
                const char* sd = qore_program_ops(ctx_pgm).parseGetScriptDir();
                if (sd) {
                    fail_key.script_dir = sd;
                }
            }
        }
        fail_key.op = op;
        if (version) {
            fail_key.version.assign(version->begin(), version->end());
        }
        fail_key.dep_restrictions = dep_restrictions;
        // a masked load gives the module other parse options, so its failure is not that of a load with another mask
        // or without one (qore#9943)
        if (load_po_mask) {
            fail_key.has_po_mask = true;
            fail_key.mask_strip = load_po_mask->strip;
            fail_key.mask_add = load_po_mask->add;
        }
        fail_key.aot_relief_dom = relief_dom;
        fail_key.has_target_pgm = (pgm != nullptr);
        if (ctx_pgm) {
            QoreParseOptions cpo = ctx_pgm->getParseOptions();
            fail_key.po_restrictions = get_inherited_module_parse_options(cpo,
                PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS | PO_ENABLE_DEBUG)
                | (cpo & (PO_NO_MODULES | PO_NO_FILESYSTEM | PO_NO_EXTERNAL_INFO));
            // Match get_masked_module_parse_options(): PO_ENABLE_DEBUG is inherited only when the target may
            // control the process, and it affects whether @debug/@assert blocks are parsed (qore#8988 fu5 S1)
            if ((cpo & PO_ENABLE_DEBUG) && !(cpo & PO_NO_PROCESS_CONTROL)) {
                fail_key.po_restrictions |= PO_ENABLE_DEBUG;
            }
            fail_key.target_sandboxed = qore_program_private::isSandboxed(ctx_pgm);
            QoreSandboxManager* own_sm = nullptr;
            QoreSandboxManager* creator_sm = nullptr;
            qore_program_private::get(*ctx_pgm)->getSandboxManagerRefs(own_sm, creator_sm);
            fail_key.own_sm_id = qore_sandbox_manager_ops::getIdImpl(own_sm);
            fail_key.creator_sm_id = qore_sandbox_manager_ops::getIdImpl(creator_sm);
            if (own_sm) {
                own_sm->deref();
            }
            if (creator_sm) {
                creator_sm->deref();
            }
            qore_program_private::getEffectiveModulePathLists(ctx_pgm, fail_key.prepended_paths,
                fail_key.appended_paths);
            qore_program_private::getReexportImportSignature(ctx_pgm, fail_key.reexport_imports);
            qore_exec_mode_t em = QEM_AST;
            if (qore_program_private::get(*ctx_pgm)->getInheritableExecMode(em)) {
                fail_key.target_exec_mode = static_cast<int>(em);
            }
            fail_key.target_library_module = qore_program_private::get(*ctx_pgm)->library_module;
        }
        // Key by the calling code's sandbox identity as well as the target Program's (qore#8988 fu1 B1)
        qore_program_id_t caller_sb_pgm_id = 0;
        fail_key.caller_sandboxed = qore_caller_is_sandboxed(&caller_sb_pgm_id);
        fail_key.caller_sb_pgm_id = fail_key.caller_sandboxed ? caller_sb_pgm_id : 0;
        QoreSandboxManager* caller_sm = nullptr;
        QoreSandboxManager* caller_policy_sm = nullptr;
        qore_caller_sandbox_refs(caller_sm, caller_policy_sm);
        fail_key.caller_sm_id = qore_sandbox_manager_ops::getIdImpl(caller_sm);
        fail_key.caller_policy_sm_id = qore_sandbox_manager_ops::getIdImpl(caller_policy_sm);
        if (caller_sm) {
            caller_sm->deref();
        }
        if (caller_policy_sm) {
            caller_policy_sm->deref();
        }
        QoreSandboxManager* lift_sm = qore_module_init_lift_manager_ref();
        fail_key.lift_sm_id = qore_sandbox_manager_ops::getIdImpl(lift_sm);
        if (lift_sm) {
            lift_sm->deref();
        }
        // Key by the calling code's non-sandboxed parse-option / trust / native-load restrictions too (qore#8988 fu1 B1)
        bool caller_po_lock = false;
        fail_key.caller_po_unresolved = qore_caller_program_creation_restrictions(fail_key.caller_po_restrictions,
            caller_po_lock, fail_key.caller_po_positive);
        fail_key.caller_untrusted = qore_caller_or_switch_target_is_untrusted_module_loader();
        fail_key.msg_limited = module_msg_hides_other_loads(ctx_pgm);
        fail_key.caller_may_load_native = qore_caller_may_load_native_code();
        fail_key.load_opt = load_opt;
        fail_key.warning_mask = warning_mask;
        fail_key.warnings_as_errors = &xsink == &wsink;
        fail_key.msg_restricted = qore_caller_no_external_info(ctx_pgm);
        return fail_key;
    };

    ModuleLoadFailCacheHolder* cache = cacheable ? get_module_load_fail_cache() : nullptr;
    ModuleLoadFailKey fail_key;
    bool key_built = false;
    uint64_t start_gen = 0;
    if (cache) {
        cache->syncGen();
        start_gen = cache->seen_gen;
        // Skip building the key on normal loads when the cache has no entries (qore#8988 fu1 S4)
        if (!cache->entries.empty()) {
            try {
                fail_key = build_fail_key();
                key_built = true;
                auto it = cache->entries.find(fail_key);
                if (it != cache->entries.end()) {
                    if (it->second.ex_chain) {
                        if (!it->second.replayed) {
                            // First cache hit in this load scope: replay the stored (already bounded) exception chain
                            // (QoreException's copy constructor already preserves arg, call stack, chained exceptions,
                            // and per-node sandboxed-origin marks, including any mark carried by the suppression note;
                            // qore#7004, qore#7232, qore#9179, qore#8988 fu3 S4).
                            QoreException* copy = new QoreException(*it->second.ex_chain);
                            qore_es_private::get(xsink)->insert(copy);
                            it->second.replayed = true;
                        } else {
                            // Subsequent cache hits in this load scope: emit a single-exception copy of the head
                            // exception with a "(failed earlier in this load)" suffix so cause, location, arg
                            // (needed by qore#7004), redaction, and sandbox mark are preserved while keeping chains
                            // bounded for both parse-time and runtime load_module() scopes (qore#9179).
                            QoreException* copy = QoreException::copyOneWithDescSuffix(*it->second.ex_chain,
                                " (failed earlier in this load)");
                            if (it->second.err_sandboxed && !copy->isSandboxed()) {
                                copy->sandboxed = true;
                                copy->sandboxed_pgm_id = it->second.err_pgm_id;
                            }
                            qore_es_private::get(xsink)->insert(copy);
                        }
                    }
                    if (not_found) {
                        *not_found = it->second.was_not_found;
                    }
                    return nullptr;
                }
            } catch (const std::bad_alloc&) {
                // OOM during cache lookup or replay copy: leave xsink and *not_found untouched and fall through to
                // loadModuleInternBody() (qore#8988 fu6 S2).
                key_built = false;
            }
        }
    }

    ModuleLoadFlagsGuard flags_guard;

    bool local_not_found = false;
    bool* nf_ptr = not_found ? not_found : &local_not_found;
    bool name_taken = false;
    QoreAbstractModule* rv;
    // the load starts again if another thread took the name of the module while the lock was released: it waits for
    // that thread, and every check is made again
    do {
        rv = loadModuleInternBody(xsink, wsink, name, pgm, reexport, op, version, src, mpgm, load_opt, warning_mask,
            mod_desc_func, path_pgm, nf_ptr, name_taken);
        // a load into a given Program, whose reference the call takes, loads no binary module
        assert(!name_taken || (!rv && !mpgm));
    } while (name_taken);

    bool this_init_failed = false;
    bool this_other_thread_failed = false;
    bool this_policy_refused = false;
    bool this_user_code_ran = false;
    flags_guard.finish(!rv && xsink, this_init_failed, this_other_thread_failed, this_policy_refused,
        this_user_code_ran);

    if (cache && !rv && xsink && !this_init_failed && !this_other_thread_failed && !this_policy_refused
            && !this_user_code_ran) {
        // Only cache if no global invalidation occurred during loadModuleInternBody()
        cache->syncGen();
        if (cache->seen_gen == start_gen) {
            if (is_cacheable_module_load_error(xsink)) {
                const QoreException* head = qore_es_private::get(xsink)->head;
                if (head) {
                    // Keep 19 exceptions + 1 suppression note = 20 total (within QORE_MAX_EXCEPTIONS) so
                    // stacked diamond DAGs cannot double exception chains per level and the suppression note
                    // remains visible in ExceptionInfo (qore#9179).
                    static constexpr size_t MODULE_LOAD_FAIL_MAX_EXCEPTIONS = 19;
                    try {
                        ModuleLoadFailEntry entry;
                        entry.ex_chain = QoreException::copyBounded(*head, MODULE_LOAD_FAIL_MAX_EXCEPTIONS);
                        entry.err_sandboxed = qore_exception_sandboxed_origin(xsink, entry.err_pgm_id);
                        entry.was_not_found = *nf_ptr;
                        if (!key_built) {
                            fail_key = build_fail_key();
                        }
                        cache->entries[std::move(fail_key)] = std::move(entry);
                    } catch (const std::bad_alloc&) {
                        // OOM while populating the negative-cache entry: skip caching and preserve the
                        // original failure already recorded in xsink (qore#9179).
                    }
                }
            }
        }
    }
    return rv;
}

int QoreModuleManager::waitForModuleLoad(const char* name, QoreProgram* ctx_pgm, ExceptionSink& xsink) {
    while (true) {
        module_load_map_t::iterator i = module_load_map.find(name);
        if (i == module_load_map.end()) {
            break;                              // NOT_LOADED: we become the single writer
        }
        ModuleLoadEntry& e = i->second;
        if (e.state == MLS_INITIALIZING) {
            if (e.owner_tid == q_gettid()) {
                // same thread already loading this feature: in-progress recursion, tolerated as before
                return 1;
            }
            // another thread is initializing this feature; detect a genuine cross-thread cycle
            // before parking, so a real circular dependency raises instead of deadlocking silently
            const int owner_tid = e.owner_tid;
            if (checkModuleLoadCycle(name, owner_tid, &e, xsink)) {
                return -1;
            }
            ++e.waiters;
            ++module_load_waiting;
#ifdef DEBUG
            dbg_load_waiter_cond.broadcast();
#endif
            int wait_rc = module_load_cond.waitWithInterrupt(mutex, &xsink);
#ifdef DEBUG
            if (wait_rc == QORE_COND_RESULT_INTERRUPTED) {
                const char* hold_mod = getenv("QORE_TEST_WAIT_FOR_TERMINAL_ON_CANCEL_MODULE");
                if (hold_mod && !strcmp(hold_mod, name)) {
                    while (true) {
                        module_load_map_t::iterator hi = module_load_map.find(name);
                        if (hi == module_load_map.end() || hi->second.owner_tid != owner_tid
                                || hi->second.state == MLS_FAILED || hi->second.state == MLS_LOADED) {
                            break;
                        }
                        module_load_cond.wait(mutex);
                    }
                }
            }
#endif
            --module_load_waiting;
            // NOTE: the entry may have been erased while we were unlocked; re-find below.  Decrement
            // the waiter count on the (possibly still-present) entry and drop our wait-for edge.
            module_load_map_t::iterator wi = module_load_map.find(name);
            if (wi != module_load_map.end() && wi->second.owner_tid == owner_tid) {
                assert(wi->second.waiters);
                --wi->second.waiters;
                // if this interrupted waiter was the last waiter on an already-terminal entry,
                // clean up the entry so later loads do not observe a stale MLS_FAILED/MLS_LOADED state
                if (wait_rc == QORE_COND_RESULT_INTERRUPTED && wi->second.waiters == 0
                        && (wi->second.state == MLS_FAILED || wi->second.state == MLS_LOADED)) {
                    module_load_map.erase(wi);
                }
            }
            clearModuleLoadWaitEdge(q_gettid());
            if (wait_rc == QORE_COND_RESULT_INTERRUPTED) {
                return -1;
            }
            continue;                           // re-check terminal state / new owner
        }
        if (e.state == MLS_FAILED) {
            if (e.owner_tid == q_gettid()) {
                // this thread's own prior load failed and left the terminal entry for parked waiters;
                // allow this thread to retry instead of misreporting it as another thread's failure
                if (e.waiters == 0) {
                    module_load_map.erase(i);
                }
                break;
            }
            // the owning thread's load failed; propagate rather than silently re-running a broken
            // binary init in every waiter (thundering herd).  Mark thread-local flag so the waiting
            // thread never caches another thread's failure under its own key (qore#8988 fu2 B1').
            module_load_last_other_thread_failed = true;
            std::string err = e.err.empty() ? std::string("LOAD-MODULE-ERROR") : e.err;
            std::string desc = e.desc;
            const bool err_sandboxed = e.err_sandboxed;
            const qore_program_id_t err_pgm_id = e.err_pgm_id;
            const bool err_host_origin = e.err_host_origin;
            const qore_program_id_t loader_pgm_id = e.loader_pgm_id;
            if (e.waiters == 0) {
                module_load_map.erase(i);       // last observer GCs the terminal entry
            }
            // sandboxed code is told neither that the load was that of other code nor the error of that code: only
            // the error of a load that the code of the same Program made (qore#9004)
            if (module_msg_hides_other_loads(ctx_pgm)
                    && !(loader_pgm_id && qore_module_load_requester_id() == loader_pgm_id)) {
                xsink.raiseException("LOAD-MODULE-ERROR", "module '%s' failed to load", name);
                return -1;
            }
            xsink.raiseException(err.c_str(), "module '%s' failed to load in another thread%s%s",
                name, desc.empty() ? "" : ": ", desc.c_str());
            // the text that sandboxed code chose is reported marked in every waiting thread (qore#7232)
            if (err_sandboxed) {
                qore_mark_last_exception_sandboxed(xsink, err_pgm_id);
            }
            // the paths of the host in the text of trusted code are scrubbed for restricted code (qore#9181)
            qore_set_last_exception_host_origin(xsink, err_host_origin);
            return -1;
        }
        // MLS_LOADED: the module is registered; GC the terminal entry if we are the last observer and
        // fall through to the module-map lookup below, which returns the loaded module
        if (e.waiters == 0) {
            module_load_map.erase(i);
        }
        break;
    }
    return 0;
}

bool QoreModuleManager::isNameTaken(const char* name) {
    module_load_map_t::iterator i = module_load_map.find(name);
    // an entry that has ended without an error is left for its waiters only; the module, if any, is registered
    if (i != module_load_map.end() && i->second.state != MLS_LOADED && i->second.owner_tid != q_gettid()) {
        return true;
    }
    QoreAbstractModule* mi = findModuleUnlocked(name);
    return mi && mi->getRegistrationTid() != q_gettid();
}

QoreAbstractModule* QoreModuleManager::loadModuleInternBody(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
        QoreProgram* pgm, bool reexport, mod_op_e op, version_list_t* version, const char* src, QoreProgram* mpgm,
        unsigned load_opt, int warning_mask, qore_binary_module_desc_t mod_desc_func, QoreProgram* path_pgm,
        bool* not_found, bool& name_taken) {
    // true if the load starts again
    const bool again = name_taken;
    name_taken = false;
    assert(!version || (version && op != MOD_OP_NONE));
#ifdef DEBUG
    if (name && !again) {
        std::lock_guard<std::mutex> lock(dbg_mod_attempts_mtx_storage.value);
        ++dbg_mod_attempts_storage.value[name];
    }
#endif

    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    // a module Program that is not handed on is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<ReferenceHolder<QoreProgram>> pholder_release(pholder);

    // temporary string buffer
    QoreString tmp_buf;
    const char* raw_path;
    bool is_bin;
    // see if "name" is a path
    if (strchrs(name, "./\\")) {
        tmp_buf = name;
        raw_path = name;

        if (tmp_buf.size() > 5 && !strcasecmp(".qmod", tmp_buf.c_str() + tmp_buf.size() - 5)) {
            is_bin = true;
        } else {
            is_bin = false;
        }
        name = get_feature_from_path(tmp_buf);
    } else {
        raw_path = nullptr;
        is_bin = false;
    }

    //printd(5, "QoreModuleManager::loadModuleIntern() name: '%s' path: '%s' reexport: %d pgm: %p\n", name,
    //    raw_path ? raw_path : "n/a", reexport, pgm);
    QoreThreadLock* unlock_lock = &mutex;

    // Program used for parse option and module search path inheritance; when there is no target Program
    // (child module loads made by attachChildModules()), the parent module's Program is used instead, so
    // that a child is resolved against the same module search path as its parent
    QoreProgram* ctx_pgm = pgm ? pgm : path_pgm;

    // the messages of the load, and of the loads that it makes, are built for the code that requests it: they name
    // files without their directories for code restricted from external information (qore#7507)
    QoreRestrictedMessageScopeHelper msg_scope(qore_caller_no_external_info(ctx_pgm));

    // check for special "qore" feature
    if (!raw_path && !strcmp(name, "qore")) {
        if (version) {
            check_qore_version(name, op, *version, xsink);
        }
        return nullptr;
    }

    // a module made unavailable in this process (qcc --without-module) fails as a module that is not installed
    // (qore#7005)
    if (qore_aot_module_unavailable(name)) {
        if (not_found) {
            *not_found = true;
        }
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s' is unavailable in this "
            "process (it is left out of the compile with qcc --without-module)", name);
        return nullptr;
    }

    if (raw_path && !src && pgm && (pgm->getParseOptions() & PO_NO_FILESYSTEM)) {
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot load module '%s' from "
            "path '%s' because PO_NO_FILESYSTEM is set", name, qore_msg_path(raw_path).c_str());
        return nullptr;
    }

    // During process teardown, refuse reloading a module whose deletion is currently in progress (e.g. a
    // self-requiring cycle from its own destructor), and allow each already-deleted module name to be reloaded at
    // most once when it is not currently loaded in map, so multiple late-loaded modules sharing an early-unloaded
    // provider succeed while ping-pong cycles terminate deterministically (qore#5578).
    if (teardown_deleting.find(name) != teardown_deleting.end()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot load module '%s': the module "
            "is already being unloaded during process shutdown", name);
        return nullptr;
    }
    if (!again && !findModuleUnlocked(name) && teardown_deleted.find(name) != teardown_deleted.end()) {
        if (!teardown_reloaded.insert(name).second) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot load module '%s': the "
                "module has already been unloaded during process shutdown", name);
            return nullptr;
        }
    }

    // check for recursive / concurrent loads: a load in progress in this thread is tolerated
    if (waitForModuleLoad(name, ctx_pgm, xsink)) {
        return nullptr;
    }

    module_map_t::iterator mmi = map.find(name);
    assert(mmi == map.end() || !strcmp(mmi->second->getName(), name));

    QoreAbstractModule* mi = (mmi == map.end() ? nullptr : mmi->second);

    // a private module and a version of a module that is not in use are kept under a name of their own, which is not
    // the name of a module that can be loaded
    if (mi && isUniqueName(name)) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot load module '%s': this is not "
            "the name of a module that can be loaded", name);
        return nullptr;
    }

    // a module that code that is not trusted loaded from outside the module path does not satisfy, and cannot be
    // reloaded by, other code, nor code with another sandbox: its file and its state are the choice of that code
    if (mi && mi->isTenantChosen() && !mayUseTenantModule(*mi, pgm)) {
        module_load_last_policy_refused = true;
        module_raise_tenant_module_refused(xsink, *mi, name, pgm);
        return nullptr;
    }

    // handle module reloads
    if (load_opt & QMLO_RELOAD) {
        assert(!version);
        assert(!src);
        // only loaded & injected modules can be reloaded
        if (!mi || !mi->isInjected()) {
            return xsink ? nullptr : mi;
        }
        // a reload parses the module again: checked as the loads below are (the reload returns before the check
        // after the lookup of a feature that the Program already has)
        if (qore_module_load_check_stack(xsink)) {
            return nullptr;
        }

        // rename module and make private
        map.erase(mmi);

        QoreString orig_name(mi->getName());
        // rename to unique name
        QoreString nname;
        getUniqueName(nname, mi->getName(), "private");
        mi->rename(nname);
        mi->setOrigName(orig_name.c_str());
        mi->setPrivate();
        assert(mi->isUser());
        addModule(mi);

        QoreString modulePath;
        if (raw_path) {
            QoreProgram* p = pgm ? pgm : (load_opt & (QMLO_REINJECT | QMLO_PRIVATE) && mpgm ? mpgm : nullptr);
            if (!p) {
                p = getProgram();
            }

            if (p) {
                modulePath = raw_path;
                q_normalize_path(modulePath, qore_program_ops(p).parseGetScriptDir());
                raw_path = modulePath.c_str();
            }
        }

        QoreAbstractModule* nmi = loadUserModuleFromPath(xsink, wsink, raw_path ? raw_path : mi->getFileName(),
            mi->getOrigName(), pgm, reexport, pholder.release(), load_opt & QMLO_REINJECT ? mpgm : nullptr, load_opt,
            warning_mask);
        if (xsink) {
            // the new version is registered if its initialization failed, or if a limit of the caller was raised after
            // it was initialized; if it cannot be parsed, a module that another thread loaded under the name in the
            // meantime can be registered: it is kept in the same way
            QoreAbstractModule* failed = nullptr;
            mmi = map.find(orig_name.c_str());
            if (mmi != map.end()) {
                failed = mmi->second;
                map.erase(mmi);
            }
            // the previous version has its own name again
            mmi = map.find(mi->getName());
            assert(mmi != map.end());
            map.erase(mmi);
            mi->resetName();
            mi->setPrivate(false);
            addModule(mi);
            if (failed) {
                addFailedReplacement(failed, mi);
            }
            return nullptr;
        }

        assert(umset.find(mi->getName()) == umset.end());
        nmi->setLink(mi);
        trySetUserModuleDependency(mi);
        return mi;
    }

    // if the feature already exists in this program, then return
    if (pgm && qore_program_private::get(*pgm)->hasFeature(name)) {
        //printd(5, "QoreModuleManager::loadModuleIntern() '%s' pgm %p has feature\n", name, pgm);

        if (load_opt & QMLO_INJECT) {
            xsink.raiseException("LOAD-MODULE-ERROR", "cannot load module '%s' for injection because the module "
                "has already been loaded", name);
        }

        // check version if necessary
        if (version) {
            // if no module is found, then this is a builtin feature
            if (!mi) {
                check_qore_version(name, op, *version, xsink);
            } else {
                check_module_version(mi, op, *version, xsink);
            }
        }

        if (mi) {
            trySetUserModuleDependency(mi);
        }
        return xsink ? nullptr : mi;
    }

    // check if parse options allow loading any modules at all
    if (pgm && (pgm->getParseOptions() & PO_NO_MODULES)) {
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "cannot load modules ('%s' " \
            "requested) into the current Program object because PO_NO_MODULES is set", name);
        return nullptr;
    }

    // the stack check sits after the returns that need no stack (the "qore" feature, a feature that the Program
    // already has) and before the merge of a loaded module, which needs stack as a new load does: see
    // qore_module_load_check_stack() and design/qore-module-structure.md
    if (qore_module_load_check_stack(xsink)) {
        return nullptr;
    }

    // if the feature already exists, then load the namespace changes into this program and register the feature
    if (mi && !(load_opt & QMLO_REINJECT)) {
        // module init failed on a prior load — don't try to add it to programs
        if (mi->isInitFailed()) {
            mi->reportInitFailure(xsink, name);
            return nullptr;
        }
        if (load_opt & QMLO_INJECT) {
            xsink.raiseException("LOAD-MODULE-ERROR", "cannot load module '%s' for injection because the " \
                "module has already been loaded; to reinject a module, call Program::loadApplyToUserModule() " \
                "with the reinject flag set to True", name);
            return nullptr;
        }

        //printd(5, "QoreModuleManager::loadModuleIntern() name: %s inject: %d, reinject: %d found: %p (%s, %s) "
        //    "injected: %d reinjected: %d\n", name, load_opt & QMLO_INJECT, load_opt & QMLO_REINJECT, mi,
        //    mi->getName(), mi->getFileName(), mi->isInjected(), mi->isReInjected());

        int rc = qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock);
        // make sure to add reexport info if the module should be reexported
        if (reexport && !xsink) {
            ModuleReExportHelper mrh(mi, true);
        }
        return rc ? nullptr : mi;
    }

    //printd(5, "QoreModuleManager::loadModuleIntern() this: %p name: %s not found\n", this, name);

    // a blacklisted module is refused before any of its forms is looked for: none of them is loaded, and a binary
    // module that is refused does not fall back to its source
    if (checkBlacklist(xsink, name)) {
        return nullptr;
    }

    // refused before anything of the module is looked for or registered
    if (check_contained_module(xsink, name)) {
        return nullptr;
    }

    // see if we are loading a user module from an explicit source
    if (src) {
        QoreString modulePath;
        if (raw_path) {
            QoreProgram* p = pgm ? pgm : (load_opt & (QMLO_REINJECT | QMLO_PRIVATE) && mpgm ? mpgm : nullptr);
            if (!p) {
                p = getProgram();
            }

            if (p) {
                modulePath = raw_path;
                q_normalize_path(modulePath, qore_program_ops(p).parseGetScriptDir());
                raw_path = modulePath.c_str();
            }
        }

        mi = loadUserModuleFromSource(xsink, wsink, raw_path ? raw_path : name, name, pgm, src, reexport,
            pholder.release(), warning_mask);
        return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
    }

    // see if this is actually a path
    if (raw_path) {
        QoreString modulePath;
        QoreProgram* p = ctx_pgm ? ctx_pgm : (load_opt & (QMLO_REINJECT | QMLO_PRIVATE) && mpgm ? mpgm : nullptr);
        if (!p) {
            p = getProgram();
        }

        if (p) {
            modulePath = raw_path;
            q_normalize_path(modulePath, qore_program_ops(p).parseGetScriptDir());
            raw_path = modulePath.c_str();
        }

        // the entry source of a separated module leads to the module, which the search finds as its directory
        auto leads_to_searched_module = [this, name] (const char* path) -> bool {
            QoreString separated_path;
            return isSearchedModulePath(path, name) || ((std::string(name) + ".qm") == q_basenameptr(path)
                && qore_explicit_source_is_separated_main(path, name, separated_path)
                && isSearchedModulePath(separated_path.c_str(), name));
        };

        if (is_bin) {
            if (mpgm) {
                xsink.raiseException("LOAD-MODULE-ERROR", "cannot load a binary module with a Program container");
                return nullptr;
            }
            if (load_opt & QMLO_REINJECT) {
                xsink.raiseException("LOAD-MODULE-ERROR", "cannot reinject module '%s' because reinjection is not "
                    "currently supported for binary modules", name);
                return nullptr;
            }

            QoreString source_path;
            QoreString separated_path;
            bool source_available = qore_find_explicit_qmod_source(raw_path, name, source_path, separated_path);
            // a link into another build of the source tree: this build's module is loaded, as when the link is found
            // in the module path, or its source if this build has none; without a source, it is not loaded
            // (qore#7030)
            QoreString own_build_path(raw_path);
            QoreString found_link;
            if (qore_skip_other_build_qmod(own_build_path, found_link)) {
                if (!source_available) {
                    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(raw_path), "AOT module '%s' "
                        "for feature '%s' links into another build of the source tree than that of this Qore "
                        "library, which has no such module, and there is no source module next to it to load "
                        "instead", qore_msg_path(raw_path).c_str(), name);
                    return nullptr;
                }
                const char* src = separated_path.size() ? separated_path.c_str() : source_path.c_str();
                mi = separated_path.size()
                    ? loadSeparatedModule(xsink, wsink, src, name, pgm, reexport, pholder.release(), path_pgm,
                        load_opt, warning_mask)
                    : loadUserModuleFromPath(xsink, wsink, src, name, pgm, reexport, pholder.release(), path_pgm,
                        load_opt, warning_mask);
                return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask,
                    unlock_lock) ? nullptr : mi;
            }
            raw_path = own_build_path.c_str();
            // an AOT module of a build tree named by its path is out of date as when it is found in the module path
            // (see load_source_for_stale_aot_module below): when one of its sources (an included file among them) has
            // changed, its source module is loaded instead, with the same warning
            if (source_available) {
                // the directory where the source module is: that of the module directory, or of the file
                std::string source_dir = separated_path.size() ? separated_path.c_str() : source_path.c_str();
                const char* dsep = q_find_last_path_sep(source_dir.c_str());
                source_dir = dsep ? source_dir.substr(0, dsep - source_dir.c_str()) : std::string(".");
                std::string stale_source;
                if (qore_build_aot_module_is_stale(raw_path, source_dir, name, p, stale_source, xsink)) {
                    const char* src = separated_path.size() ? separated_path.c_str() : source_path.c_str();
                    mi = separated_path.size()
                        ? loadSeparatedModule(xsink, wsink, src, name, pgm, reexport, pholder.release(),
                            load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask)
                        : loadUserModuleFromPath(xsink, wsink, src, name, pgm, reexport, pholder.release(),
                            load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
                    if (mi && !xsink) {
                        qore_warn_stale_aot_module(xsink, wsink, warning_mask, name, raw_path, source_path.c_str(),
                            stale_source.c_str());
                    } else {
                        ExceptionSink stale_xsink;
                        stale_xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(raw_path), "AOT module "
                            "'%s' for feature '%s' is out of date: its source '%s' has changed since it was compiled; "
                            "rebuild the AOT module", qore_msg_path(raw_path).c_str(), name,
                            qore_msg_path(stale_source.c_str()).c_str());
                        qore_raise_binary_module_source_fallback_error(xsink, name, raw_path, source_path.c_str(),
                            stale_xsink);
                    }
                    return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask,
                        unlock_lock) ? nullptr : mi;
                }
                if (xsink) {
                    return nullptr;
                }
            } else {
                // no source module next to it (a module of a build tree named by its path in the build tree): an
                // out-of-date module cannot be replaced by its source, and is not loaded, as an AOT module whose
                // dependency is another module than the one it was compiled against
                std::string module_dir = raw_path;
                const char* dsep = q_find_last_path_sep(module_dir.c_str());
                module_dir = dsep ? module_dir.substr(0, dsep - module_dir.c_str()) : std::string(".");
                std::string stale_source;
                if (qore_build_aot_module_is_stale(raw_path, module_dir, name, p, stale_source, xsink)) {
                    xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(raw_path), "AOT module '%s' for "
                        "feature '%s' is out of date: its source '%s' has changed since it was compiled, and there "
                        "is no source module next to it to load instead; rebuild the AOT module",
                        qore_msg_path(raw_path).c_str(), name,
                        qore_msg_path(stale_source.c_str()).c_str());
                    return nullptr;
                }
                if (xsink) {
                    return nullptr;
                }
            }
            ExceptionSink binary_xsink;
            QoreModuleLoadSinkGuard binary_xsink_guard(binary_xsink);
            mi = loadBinaryModuleFromPath(binary_xsink, raw_path, name, reexport, pholder.release(), p,
                load_opt, mod_desc_func, source_available,
                &wsink == &xsink ? nullptr : &wsink, warning_mask, found_link.empty() ? nullptr : found_link.c_str(),
                nullptr, name_taken);
            if (name_taken) {
                return nullptr;
            }
            if (binary_xsink) {
                if (qore_binary_load_error_can_fallback_to_source(binary_xsink) && source_available) {
                    if (separated_path.size()) {
                        mi = loadSeparatedModule(xsink, wsink, separated_path.c_str(), name, pgm, reexport, nullptr,
                            load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
                    } else {
                        mi = loadUserModuleFromPath(xsink, wsink, source_path.c_str(), name, pgm, reexport, nullptr,
                            load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
                    }
                    if (mi && !xsink) {
                        qore_warn_binary_module_source_fallback(xsink, wsink, warning_mask, name, raw_path,
                            source_path.c_str(), binary_xsink);
                        QoreModuleLoadDroppedExceptions::drop(binary_xsink);
                    } else {
                        qore_raise_binary_module_source_fallback_error(xsink, name, raw_path, source_path.c_str(),
                            binary_xsink);
                    }
                } else {
                    xsink.assimilate(binary_xsink);
                }
            }
        } else if (!isTrustedModulePath(raw_path) && !leads_to_searched_module(raw_path)
                && check_module_source_policy(raw_path, xsink)) {
            // under a sandbox policy, a path that the policy denies is denied before anything about it is told
            // (qore#7518)
            return nullptr;
        } else if (QoreDir::folder_exists(modulePath, xsink)) {
            if (!has_separated_module_main(raw_path, name)) {
                xsink.raiseException("LOAD-MODULE-ERROR", "cannot load separated user module '%s' from directory "
                    "'%s': missing main module source '%s.qm'", name, qore_msg_path(raw_path).c_str(), name);
                return nullptr;
            }
            mi = loadSeparatedModule(xsink, wsink, raw_path, name, pgm, reexport, pholder.release(),
                load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
        } else {
            // the entry source of a separated module given by its path is loaded with the module's other sources,
            // as when the module is found by name or its directory is given
            QoreString separated_path;
            std::string entry = std::string(name) + ".qm";
            if (entry == q_basenameptr(raw_path)
                    && qore_explicit_source_is_separated_main(raw_path, name, separated_path)) {
                mi = loadSeparatedModule(xsink, wsink, separated_path.c_str(), name, pgm, reexport,
                    pholder.release(), load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
            } else {
                mi = loadUserModuleFromPath(xsink, wsink, raw_path, name, pgm, reexport, pholder.release(),
                    load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask);
            }
        }

        return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
    }

    // otherwise, try to find module in the module path
    QoreString str;
    struct stat sb;

    // Build the effective search path: per-Program prepended paths FIRST (most-recently-added at
    // index 0 per design doc), then the process-global moduleDirList, then per-Program appended
    // paths LAST.  We collect raw pointers to avoid copying strings.  See
    // design/qore-module-structure.md "Module Search Path".
    // The Program's lists include those of the AOT modules whose dependencies this thread is resolving for it, as
    // the Program of each such module will have them (see QoreModulePathScope)
    // The process-global list is copied: it can change while the lock is released.
    std::vector<const std::string*> search_paths;
    std::vector<std::string> ctx_prepended, ctx_appended;
    const std::vector<std::string> process_dirs(moduleDirList.begin(), moduleDirList.end());
    qore_program_private::getEffectiveModulePathLists(ctx_pgm, ctx_prepended, ctx_appended);
    for (const std::string& p : ctx_prepended) {
        search_paths.push_back(&p);
    }
    for (const std::string& p : process_dirs) {
        search_paths.push_back(&p);
    }
    for (const std::string& p : ctx_appended) {
        search_paths.push_back(&p);
    }
    // true for a directory of the process-wide module path, which only trusted code sets (see QoreModuleFoundIn): a
    // directory that a Program prepends or appends with the same name is the same directory
    auto is_process_module_dir = [this] (const std::string& dir) -> bool {
        for (const std::string& p : moduleDirList) {
            if (p == dir) {
                return true;
            }
        }
        return false;
    };
    // true for a directory that code that is not trusted added to the module path of the Program searched (see
    // QoreModuleFoundIn::tenant_path; qore#7908)
    // (read under the Program's lock: a parse in it can add to them meanwhile)
    // (also a directory of the scope of an AOT module that such code chose, whose dependencies this thread loads)
    auto is_tenant_module_dir = [ctx_pgm] (const std::string& dir) -> bool {
        return qore_program_private::isEffectiveTenantModulePath(ctx_pgm, dir);
    };
    // true for a module found in such a directory (QoreModuleFoundIn::tenant_path), except in a directory that is also
    // a directory of the process-wide module path by the same spelling and that is the directory of library code in
    // which the name is found first (findTrustedModule()): the module found there is then the library module of the
    // name, the one that every other user gets, so adding that directory to its own module path changes neither which
    // module the name loads nor whether it is library code (a dependency of the code's own module from the
    // process-wide module path, for example); a library directory that the code adds by another spelling, and any
    // other library directory, stay its choice (qore#7908)
    auto is_tenant_found = [&] (const std::string& dir) -> bool {
        if (!is_tenant_module_dir(dir)) {
            return false;
        }
        if (!is_process_module_dir(dir)) {
            return true;
        }
        std::string library_dir;
        if (findTrustedModule(name, &library_dir, true).empty()) {
            return true;
        }
        std::unique_ptr<char, decltype(&free)> real_dir(realpath(dir.c_str(), nullptr), &free);
        std::unique_ptr<char, decltype(&free)> real_library_dir(realpath(library_dir.c_str(), nullptr), &free);
        return !real_dir || !real_library_dir || strcmp(real_dir.get(), real_library_dir.get());
    };

    // Installed AOT artifacts and sources can occupy different module directories
    // (for example /usr/lib/<triplet>/qore-modules and /usr/share/qore-modules).
    // Locate fallback source in the effective search order before loading a binary,
    // so optional-dependency checks also know whether source is available.
    auto find_user_module_source_dir = [&](std::string& source_dir) -> bool {
        size_t count = 0;
        for (const std::string* path : search_paths) {
            if (++count % 100 == 0 && qore_check_cancel(&xsink, "module source lookup")) {
                return false;
            }
            QoreString source_path;
            bool separated = false;
            if (qore_find_user_module_source(*path, name, source_path, separated)) {
                source_dir = *path;
                return true;
            }
        }
        return false;
    };

    auto load_user_module_source = [&](const std::string& dir, bool& found,
            QoreString* found_source_path = nullptr) -> QoreAbstractModule* {
        QoreString source_path;
        bool separated = false;
        if (!qore_find_user_module_source(dir, name, source_path, separated)) {
            found = false;
            return nullptr;
        }
        found = true;
        // where it was found: whether it is library code does not depend on the form of the directory's path
        // (qore#7319)
        QoreModuleFoundIn found_in{dir.c_str(), separated ? std::string(name) : std::string(name) + ".qm",
            is_process_module_dir(dir), is_tenant_found(dir)};

        if (!q_absolute_path(source_path.c_str())) {
            q_normalize_path(source_path);
        }

        if (separated) {
            if (found_source_path) {
                *found_source_path = source_path;
                found_source_path->sprintf(QORE_DIR_SEP_STR "%s.qm", name);
            }
            return loadSeparatedModule(xsink, wsink, source_path.c_str(), name, pgm, reexport, pholder.release(),
                load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask, &found_in);
        }
        if (found_source_path) {
            *found_source_path = source_path;
        }
        return loadUserModuleFromPath(xsink, wsink, source_path.c_str(), name, pgm, reexport, pholder.release(),
            load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask, &found_in);
    };

    // an AOT module of a build tree (linked into a source tree, or a built module with its depfile) is not loaded if
    // one of its sources has changed: the source module is loaded instead, with a warning that the AOT module must be
    // rebuilt; source_dir is the directory of the module path where its source module was found (with no source
    // module found there, the module is refused: see refuse_stale_aot_module_without_source below)
    auto load_source_for_stale_aot_module = [&](const char* qmod_path, const std::string& source_dir,
            QoreAbstractModule*& rv) -> bool {
        std::string stale_source;
        if (!qore_build_aot_module_is_stale(qmod_path, source_dir, name, ctx_pgm, stale_source, xsink)) {
            return false;
        }
        bool source_found = false;
        QoreString source_path;
        rv = load_user_module_source(source_dir, source_found, &source_path);
        if (!source_found) {
            // nothing to load instead: the out-of-date module is not loaded, as when it is named by its path (see
            // loadModuleIntern() above)
            xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(qmod_path), "AOT module '%s' for feature "
                "'%s' is out of date: its source '%s' has changed since it was compiled, and there is no source "
                "module to load instead; rebuild the AOT module", qore_msg_path(qmod_path).c_str(), name,
                qore_msg_path(stale_source.c_str()).c_str());
            rv = nullptr;
            return true;
        }
        if (rv && !xsink) {
            qore_warn_stale_aot_module(xsink, wsink, warning_mask, name, qmod_path, source_path.c_str(),
                stale_source.c_str());
        } else {
            // the source failed: why the AOT module was not loaded follows its error, as for an AOT module that
            // fails to load (see qore_raise_binary_module_source_fallback_error())
            ExceptionSink stale_xsink;
            stale_xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(qmod_path), "AOT module '%s' for "
                "feature '%s' is out of date: its source '%s' has changed since it was compiled; rebuild the AOT "
                "module", qore_msg_path(qmod_path).c_str(), name, qore_msg_path(stale_source.c_str()).c_str());
            qore_raise_binary_module_source_fallback_error(xsink, name, qmod_path, source_path.c_str(),
                stale_xsink);
        }
        return true;
    };

    // an out-of-date AOT module of a build tree without a source module to load instead is not loaded, as when it is
    // named by its path (see above); it is checked with the directory of the AOT module as the source directory (see
    // qore_build_aot_module_is_stale()), which only a linked module without a dependency file uses
    auto refuse_stale_aot_module_without_source = [&](const char* qmod_path) -> bool {
        std::string module_dir = qmod_path;
        const char* dsep = q_find_last_path_sep(module_dir.c_str());
        module_dir = dsep ? module_dir.substr(0, dsep - module_dir.c_str()) : std::string(".");
        std::string stale_source;
        if (!qore_build_aot_module_is_stale(qmod_path, module_dir, name, ctx_pgm, stale_source, xsink)) {
            return static_cast<bool>(xsink);
        }
        xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(qmod_path), "AOT module '%s' for feature "
            "'%s' is out of date: its source '%s' has changed since it was compiled, and there is no source module "
            "to load instead; rebuild the AOT module", qore_msg_path(qmod_path).c_str(), name,
            qore_msg_path(stale_source.c_str()).c_str());
        return true;
    };

    for (const std::string* path_ptr : search_paths) {
        const std::string& dir = *path_ptr;
        // Per module directory, the preference order is:
        //   1. `<name>-api-<x>.<y>.qmod` (binary, matching an active API version)
        //   2. `<name>.qmod`             (binary, no API suffix — AOT-compiled user
        //                                 modules land here)
        //   3. `<name>.qm`               (user module source)
        //   4. `<name>/`                 (split module folder, handled below)
        // Binary forms (2) MUST be preferred over (3): when an AOT-compiled module
        // is deployed alongside its source, the host expects the compiled artifact
        // to win.  Prior to this structure, the `.qm` check was nested inside the
        // API-version loop and intercepted the lookup before the bare `.qmod`
        // fallthrough at ai==qore_mod_api_list_len, causing AOT builds to be
        // silently ignored (Phase 1.5 investigation, 2026-04-18).
        for (unsigned ai = 0; ai <= qore_mod_api_list_len; ++ai) {
            // build path to binary module
            str.clear();
            str.sprintf("%s" QORE_DIR_SEP_STR "%s", dir.c_str(), name);

            // make new extension string
            if (ai < qore_mod_api_list_len) {
                str.sprintf("-api-%d.%d.qmod", qore_mod_api_list[ai].major, qore_mod_api_list[ai].minor);
            } else {
                str.concat(".qmod");
            }

            //printd(5, "ModuleManager::loadModule(%s) trying binary module: %s\n", name, str.c_str());
            // the name that the search appended to the directory, taken before qore_find_build_qmod() can replace
            // the path with this build's module (qore#7319)
            const std::string found_rel = qore_module_found_rel(str, dir);
            // a link into another build of the source tree: this build's module, or none (qore#7030)
            QoreString found_link;
            if (qore_find_build_qmod(str, found_link, sb)) {
                if (mpgm) {
                    // `mpgm` means the caller needs to inject the module INTO a
                    // specific Program container (loadApplyToUserModule and
                    // friends).  Binary / AOT-compiled modules have their
                    // namespace baked in and cannot be injected this way.  Fall
                    // through to the `.qm` source search below rather than
                    // erroring — if the source form exists alongside the `.qmod`
                    // (common for qlib modules installed with both forms), use
                    // it.  If neither `.qm` nor a split module folder exists,
                    // loadModule will surface a "feature not found" error later,
                    // which is more informative than "binary + Program" here.
                    break;
                }
                // only a binary module without an API suffix falls back to the source module
                std::string source_dir;
                bool source_available = ai == qore_mod_api_list_len && find_user_module_source_dir(source_dir);
                if (xsink) {
                    return nullptr;
                }
                // an AOT user module has no API suffix; a native binary module is not checked against sources
                if (!source_available && ai == qore_mod_api_list_len
                        && refuse_stale_aot_module_without_source(str.c_str())) {
                    return nullptr;
                }
                if (source_available && load_source_for_stale_aot_module(str.c_str(), source_dir, mi)) {
                    return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask,
                        unlock_lock) ? nullptr : mi;
                }
                if (xsink) {
                    return nullptr;
                }
                ExceptionSink binary_xsink;
                QoreModuleLoadSinkGuard binary_xsink_guard(binary_xsink);
                // where it was found: whether it is library code does not depend on the form of the directory's
                // path (qore#7319)
                QoreModuleFoundIn found_in{dir.c_str(), found_rel, is_process_module_dir(dir),
                    is_tenant_found(dir)};
                mi = loadBinaryModuleFromPath(binary_xsink, str.c_str(), name, reexport, pholder.release(),
                    ctx_pgm, load_opt, mod_desc_func, source_available,
                    &wsink == &xsink ? nullptr : &wsink, warning_mask,
                    found_link.empty() ? nullptr : found_link.c_str(), &found_in, name_taken);
                if (name_taken) {
                    return nullptr;
                }
                if (binary_xsink) {
                    if (ai == qore_mod_api_list_len && qore_binary_load_error_can_fallback_to_source(binary_xsink)) {
                        bool source_found = false;
                        QoreString source_path;
                        if (source_available) {
                            mi = load_user_module_source(source_dir, source_found, &source_path);
                        }
                        if (source_found) {
                            if (mi && !xsink) {
                                qore_warn_binary_module_source_fallback(xsink, wsink, warning_mask, name,
                                    str.c_str(), source_path.c_str(), binary_xsink);
                                QoreModuleLoadDroppedExceptions::drop(binary_xsink);
                            } else {
                                qore_raise_binary_module_source_fallback_error(xsink, name, str.c_str(),
                                    source_path.c_str(), binary_xsink);
                            }
                        } else {
                            xsink.assimilate(binary_xsink);
                        }
                    } else {
                        xsink.assimilate(binary_xsink);
                    }
                }
                return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
            }
        }

        // No flat `.qmod` form — try the subdir `.qmod` form.  Split-dir
        // AOT-compiled modules land at `<dir>/<name>/<name>.qmod` so that
        // `get_script_dir()` during AOT init resolves to a directory
        // containing sibling resources (logo SVGs, asyncapi YAMLs, etc.).
        // This path wins over the `.qm` source inside the same folder —
        // binary forms MUST be preferred over source, matching the flat
        // `.qmod` > `.qm` rule above.
        for (unsigned ai = 0; ai <= qore_mod_api_list_len; ++ai) {
            str.clear();
            str.sprintf("%s" QORE_DIR_SEP_STR "%s" QORE_DIR_SEP_STR "%s",
                dir.c_str(), name, name);
            if (ai < qore_mod_api_list_len) {
                str.sprintf("-api-%d.%d.qmod", qore_mod_api_list[ai].major, qore_mod_api_list[ai].minor);
            } else {
                str.concat(".qmod");
            }
            // as above (qore#7319)
            const std::string found_rel = qore_module_found_rel(str, dir);
            // as above (qore#7030)
            QoreString found_link;
            if (qore_find_build_qmod(str, found_link, sb)) {
                if (mpgm) {
                    // As above: `mpgm` means the caller wants to inject
                    // into a specific Program container, which binary
                    // modules can't satisfy.  Fall through to source
                    // search.
                    break;
                }
                // only a binary module without an API suffix falls back to the source module
                std::string source_dir;
                bool source_available = ai == qore_mod_api_list_len && find_user_module_source_dir(source_dir);
                if (xsink) {
                    return nullptr;
                }
                // an AOT user module has no API suffix; a native binary module is not checked against sources
                if (!source_available && ai == qore_mod_api_list_len
                        && refuse_stale_aot_module_without_source(str.c_str())) {
                    return nullptr;
                }
                if (source_available && load_source_for_stale_aot_module(str.c_str(), source_dir, mi)) {
                    return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask,
                        unlock_lock) ? nullptr : mi;
                }
                if (xsink) {
                    return nullptr;
                }
                ExceptionSink binary_xsink;
                QoreModuleLoadSinkGuard binary_xsink_guard(binary_xsink);
                // where it was found: whether it is library code does not depend on the form of the directory's
                // path (qore#7319)
                QoreModuleFoundIn found_in{dir.c_str(), found_rel, is_process_module_dir(dir),
                    is_tenant_found(dir)};
                mi = loadBinaryModuleFromPath(binary_xsink, str.c_str(), name, reexport, pholder.release(),
                    ctx_pgm, load_opt, mod_desc_func, source_available,
                    &wsink == &xsink ? nullptr : &wsink, warning_mask,
                    found_link.empty() ? nullptr : found_link.c_str(), &found_in, name_taken);
                if (name_taken) {
                    return nullptr;
                }
                if (binary_xsink) {
                    if (ai == qore_mod_api_list_len && qore_binary_load_error_can_fallback_to_source(binary_xsink)) {
                        bool source_found = false;
                        QoreString source_path;
                        if (source_available) {
                            mi = load_user_module_source(source_dir, source_found, &source_path);
                        }
                        if (source_found) {
                            if (mi && !xsink) {
                                qore_warn_binary_module_source_fallback(xsink, wsink, warning_mask, name,
                                    str.c_str(), source_path.c_str(), binary_xsink);
                                QoreModuleLoadDroppedExceptions::drop(binary_xsink);
                            } else {
                                qore_raise_binary_module_source_fallback_error(xsink, name, str.c_str(),
                                    source_path.c_str(), binary_xsink);
                            }
                        } else {
                            xsink.assimilate(binary_xsink);
                        }
                    } else {
                        xsink.assimilate(binary_xsink);
                    }
                }
                return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
            }
        }

        // No `.qmod` form exists in this directory — try the `.qm` source.
        str.clear();
        str.sprintf("%s" QORE_DIR_SEP_STR "%s.qm", dir.c_str(), name);
        if (!stat(str.c_str(), &sb)) {
            // see if this is a relative path; if so normalize it; we cannot send a relative path to
            // loadUserModuleFromPath(), since it will try to normalize the path using the current program's
            // directory as the cwd
            if (!q_absolute_path(str.c_str())) {
                q_normalize_path(str);
            }
            // where it was found: whether it is library code does not depend on the form of the directory's path
            // (qore#7319)
            QoreModuleFoundIn found_in{dir.c_str(), std::string(name) + ".qm", is_process_module_dir(dir),
                is_tenant_found(dir)};
            mi = loadUserModuleFromPath(xsink, wsink, str.c_str(), name, pgm, reexport, pholder.release(),
                load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask, &found_in);
            return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
        }

        // check whether it is a module folder
        QoreString modulePath(dir);
        modulePath += QORE_DIR_SEP_STR;
        modulePath += name;

        if (QoreDir::folder_exists(modulePath, xsink)) {
            if (!has_separated_module_main(modulePath.c_str(), name)) {
                continue;
            }
            // Search paths are relative to the process cwd, just as for flat .qm files above.
            // Resolve them before the separated loader normalizes metadata against the importing
            // Program's directory; otherwise relative paths acquire that directory a second time.
            if (!q_absolute_path(modulePath.c_str())) {
                q_normalize_path(modulePath);
            }
            //printd(5, "ModuleManager::loadModule(%s) found separated module: %s\n", name, modulePath.c_str());
            // as above (qore#7319)
            QoreModuleFoundIn found_in{dir.c_str(), std::string(name), is_process_module_dir(dir),
                is_tenant_found(dir)};
            mi = loadSeparatedModule(xsink, wsink, modulePath.c_str(), name, pgm, reexport, pholder.release(),
                load_opt & QMLO_REINJECT ? mpgm : path_pgm, load_opt, warning_mask, &found_in);
            return qore_check_load_module_intern(mi, op, version, pgm, xsink, wsink, warning_mask, unlock_lock) ? nullptr : mi;
        }
    }

    // the module does not exist in the module path; child module attachment uses this to tell an absent
    // child module (not an error) from one that is present but cannot be loaded
    if (not_found) {
        *not_found = true;
    }

    // the directories of the module path are external information: code restricted from it is not given them, nor
    // are the modules that its loads require (see QoreRestrictedMessageScopeHelper)
    if (qore_msg_restricted()) {
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("feature '%s' is not builtin and no module "
            "with this name could be found in the module path", qore_msg_text(name).c_str()));
        qore_append_unsupported_api_modules(**desc, search_paths, name, true);
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), desc.release());
        return nullptr;
    }
    // the feature name and each directory are shown valid in the default encoding (qore#9064)
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("feature '%s' is not builtin and no module with "
        "this name could be found in the module path: ", qore_msg_text(name).c_str()));
    if (!ctx_prepended.empty()) {
        bool first = true;
        for (const std::string& p : ctx_prepended) {
            desc->sprintf("%s%s", first ? "" : ":", qore_msg_text(p.c_str()).c_str());
            first = false;
        }
        desc->concat(':');
    }
    moduleDirList.appendPath(**desc);
    for (const std::string& p : ctx_appended) {
        desc->sprintf(":%s", qore_msg_text(p.c_str()).c_str());
    }
    qore_append_unsupported_api_modules(**desc, search_paths, name);
    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), desc.release());
    return nullptr;
}


//! Returns true if \a rel is a name that the module search appends: relative, with no empty, \c "." or \c ".."
//! component
static bool qore_module_found_rel_is_clean(const std::string& rel) {
    if (rel.empty() || rel[0] == '/') {
        return false;
    }
    size_t start = 0;
    while (true) {
        size_t end = rel.find('/', start);
        std::string c = rel.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (c.empty() || c == "." || c == "..") {
            return false;
        }
        if (end == std::string::npos) {
            return true;
        }
        start = end + 1;
    }
}

//! Returns true if \a file is the name of a module file in a module directory named \a dir_name
/** The forms that the module search finds in a module's own directory: \c "<name>.qm" (a separated module's main
    source), \c "<name>.qmod" and \c "<name>-api-X.Y.qmod" (a split AOT or binary module)
*/
static bool qore_module_file_in_own_dir(const std::string& dir_name, const std::string& file) {
    if (dir_name.empty() || dir_name == "." || dir_name == ".." || file.size() <= dir_name.size()
        || file.compare(0, dir_name.size(), dir_name)) {
        return false;
    }
    std::string rest = file.substr(dir_name.size());
    if (rest == ".qm" || rest == ".qmod") {
        return true;
    }
    return rest.size() > 10 && !rest.compare(0, 5, "-api-") && !rest.compare(rest.size() - 5, 5, ".qmod");
}

//! Sets \a location to where the module at \a path is: the canonical path of the directory that holds its entry,
//! followed by the entry
/** The entry of a module is the file itself, or the module's own directory for a file in it (see
    qore_module_file_in_own_dir()), as the module search finds it (see QoreModuleManager::loadModuleIntern()); the
    entry is not resolved, so a link in a module directory, to a file or to a module's own directory, stays where it
    is, while a link to another directory in the path is resolved (qore#7319).

    @return false if the path has no usable last component (empty, \c "." or \c "..") or the directory cannot be
    resolved, so that the caller treats the path as not library code (fails closed)
*/
static bool qore_module_canonical_location(const char* path, std::string& location) {
    std::string p(path);
    // a trailing separator does not name another component (a separated module's directory)
    while (p.size() > 1 && p.back() == '/') {
        p.pop_back();
    }
    auto split = [] (const std::string& s, std::string& dir, std::string& name) {
        size_t sep = s.rfind('/');
        dir = sep == std::string::npos ? std::string(".") : (sep ? s.substr(0, sep) : std::string("/"));
        name = sep == std::string::npos ? s : s.substr(sep + 1);
    };
    std::string dir, name;
    split(p, dir, name);
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    // a file in a module's own directory: the entry is that directory
    if (dir != "." && dir != "/") {
        std::string parent, dir_name;
        split(dir, parent, dir_name);
        if (qore_module_file_in_own_dir(dir_name, name)) {
            dir = parent;
            name = dir_name + "/" + name;
        }
    }
    std::unique_ptr<char, decltype(&free)> real_dir(realpath(dir.c_str(), nullptr), &free);
    if (!real_dir) {
        return false;
    }
    location = real_dir.get();
    if (location.back() != '/') {
        location += '/';
    }
    location += name;
    return true;
}

bool QoreModuleManager::isTrustedModuleDir(const char* dir) const {
    if (!dir || !*dir) {
        return false;
    }
    std::unique_ptr<char, decltype(&free)> real_dir(realpath(dir, nullptr), &free);
    if (!real_dir) {
        return false;
    }
    for (const TrustedModuleDir& td : trusted_module_dirs) {
        if (!strcmp(real_dir.get(), td.real.c_str()) || !strcmp(real_dir.get(), td.named.c_str())) {
            return true;
        }
    }
    return false;
}

bool QoreModuleManager::isTrustedModulePath(const char* path, std::string* load_path,
        const QoreModuleFoundIn* found_in) const {
    // a path that a parse directive of a restricted target Program gives is that Program's choice, wherever it points
    // (qore#7908), except a path to the module that the search for the name loads (see isLibraryModuleLoad())
    if (!found_in && qore_module_path_is_target_directive_choice()) {
        return false;
    }
    return isTrustedModuleLocation(path, load_path, found_in);
}

bool QoreModuleManager::isTrustedModuleLocation(const char* path, std::string* load_path,
        const QoreModuleFoundIn* found_in) const {
    if (!path || !*path) {
        return false;
    }
    auto within = [] (const char* name, size_t nlen, const std::string& dir) -> bool {
        return !dir.empty() && nlen > dir.size() + 1 && !strncmp(name, dir.c_str(), dir.size())
            && name[dir.size()] == '/';
    };
    // a module that the module search found: judged by where it was found, whatever the form of the directory's path
    // (a directory that a Program prepends is judged by its canonical path only), so that a link or a linked
    // directory under a module directory is library code as when it is reached by its plain path (qore#7319)
    if (found_in) {
        // a directory that code that is not trusted added to the module path is never one of library code, wherever
        // it points (a subdirectory or another spelling of a library directory, for example): that code chose it
        // (qore#7908); the search does not mark the library module of a name that it finds in such a directory that
        // is the same-spelled directory of the process-wide module path where the name is found first (see
        // QoreModuleFoundIn::tenant_path)
        if (found_in->tenant_path) {
            return false;
        }
        // the name that the search appended; never a name from the caller (fails closed)
        assert(qore_module_found_rel_is_clean(found_in->rel));
        if (!found_in->dir || !*found_in->dir || !qore_module_found_rel_is_clean(found_in->rel)) {
            return false;
        }
        std::unique_ptr<char, decltype(&free)> real_dir(realpath(found_in->dir, nullptr), &free);
        if (!real_dir) {
            return false;
        }
        std::string d = real_dir.get();
        for (const TrustedModuleDir& dir : trusted_module_dirs) {
            if ((!dir.real.empty() && d == dir.real) || (!dir.named.empty() && d == dir.named)
                || within(d.c_str(), d.size(), dir.real) || within(d.c_str(), d.size(), dir.named)) {
                if (load_path) {
                    *load_path = d + (d.back() == '/' ? "" : "/") + found_in->rel;
                }
                return true;
            }
        }
        return false;
    }
    // a module given by its path: judged by where it is, as the module search judges where it found a module: the
    // canonical path of the directory that holds its entry (see qore_module_canonical_location()) must be a
    // directory of library code or be within one, whatever the form of the path, so that a link in a module directory
    // (also one whose target does not exist, which the loader can replace with this build's module, qore#7030) is
    // library code, while a file in a linked directory in a module directory that leads elsewhere is not (qore#7319).
    // A relative path is resolved against the current directory, as open() and dlopen() resolve it, and a trusted
    // load uses the path judged here (load_path), so the file loaded is always the file judged; relative paths are
    // legitimate here: a binary or AOT module given by a path in a relative module directory (a relative
    // QORE_MODULE_DIR entry, for example) keeps a relative path, while explicit paths from a Program are made
    // absolute before they reach this check
    std::string location;
    if (!qore_module_canonical_location(path, location)) {
        return false;
    }
    for (const TrustedModuleDir& dir : trusted_module_dirs) {
        if (within(location.c_str(), location.size(), dir.real)
            || within(location.c_str(), location.size(), dir.named)) {
            if (load_path) {
                *load_path = location;
            }
            return true;
        }
    }
    // or by the file that it is: a path whose canonical file is in a module directory, such as a link elsewhere to an
    // installed module, is library code, loaded by its canonical path, so that the file loaded is the file judged;
    // a file that does not exist is not library code (fails closed)
    std::unique_ptr<char, decltype(&free)> real(realpath(path, nullptr), &free);
    if (!real) {
        return false;
    }
    size_t rlen = strlen(real.get());
    for (const TrustedModuleDir& dir : trusted_module_dirs) {
        if (within(real.get(), rlen, dir.real) || within(real.get(), rlen, dir.named)) {
            if (load_path) {
                *load_path = real.get();
            }
            return true;
        }
    }
    return false;
}

//! Returns the file or directory in a module directory that a module with the name given is loaded from, or ""
/** The forms and their order are those of the module search in QoreModuleManager::loadModuleIntern(): a binary
    module for each active API version and an AOT module, flat (\c dir/name...) and then split
    (\c dir/name/name...), the source module \c dir/name.qm, and a separated module directory \c dir/name with
    \c name.qm in it.  The name is used as is: no pattern matching takes place.

    @param dir the module directory
    @param name the module's name
    @param as_search true to find an AOT module exactly as the search does (qore_find_build_qmod(): in a build tree, a
    link into another build of the source tree is skipped when this build has no such module, and a link whose target
    is gone is found when it has), so that the result is the module that the search loads from the directory; false to
    find also an AOT module that the search skips (one that stat() finds), so that a check of a library module's name
    finds every file that could be one (fails closed)
*/
static std::string qore_find_module_in_dir(const std::string& dir, const char* name, bool as_search) {
    struct stat sb;
    for (bool split : {false, true}) {
        QoreString base(dir.c_str());
        base.sprintf(QORE_DIR_SEP_STR "%s", name);
        if (split) {
            base.sprintf(QORE_DIR_SEP_STR "%s", name);
        }
        for (unsigned ai = 0; ai <= qore_mod_api_list_len; ++ai) {
            QoreString path(base);
            if (ai < qore_mod_api_list_len) {
                path.sprintf("-api-%d.%d.qmod", qore_mod_api_list[ai].major, qore_mod_api_list[ai].minor);
            } else {
                path.concat(".qmod");
            }
            // qore_find_build_qmod() can replace the path with this build's module: the path found is the one in the
            // directory, as the search records it
            QoreString used(path);
            QoreString found_link;
            if (qore_find_build_qmod(used, found_link, sb) || (!as_search && !stat(path.c_str(), &sb))) {
                return path.c_str();
            }
        }
    }
    QoreString path(dir.c_str());
    path.sprintf(QORE_DIR_SEP_STR "%s.qm", name);
    if (!stat(path.c_str(), &sb)) {
        return path.c_str();
    }
    path = dir.c_str();
    path.sprintf(QORE_DIR_SEP_STR "%s", name);
    if (!stat(path.c_str(), &sb) && S_ISDIR(sb.st_mode) && has_separated_module_main(path.c_str(), name)) {
        return path.c_str();
    }
    return std::string();
}

std::string QoreModuleManager::findTrustedModule(const char* name, std::string* found_dir, bool as_search) const {
    // a feature name has no directory separator; one that has one names no module in a module directory
    if (!name || !*name || strchr(name, '/') || strchr(name, '\\')) {
        return std::string();
    }
    for (const TrustedModuleDir& td : trusted_module_dirs) {
        for (const std::string* dir : {&td.named, &td.real}) {
            if (dir->empty() || (dir == &td.real && td.real == td.named)) {
                continue;
            }
            std::string found = qore_find_module_in_dir(*dir, name, as_search);
            if (!found.empty()) {
                if (found_dir) {
                    *found_dir = *dir;
                }
                return found;
            }
        }
    }
    return std::string();
}

//! returns true if the module load about to start in this thread is that of a dependency of a library AOT module before
//! the module's initialization (see qore_module_load_is_library_aot_dependency(); qore#6874)
static bool qore_module_next_load_is_library_aot_dependency(const char* feature);

//! Returns true if both paths lead to the same module: to the same entry (see qore_module_canonical_location()) or to
//! the same existing file or directory
static bool qore_module_paths_are_same(const char* path1, const char* path2) {
    std::string l1, l2;
    if (qore_module_canonical_location(path1, l1) && qore_module_canonical_location(path2, l2) && l1 == l2) {
        return true;
    }
    std::unique_ptr<char, decltype(&free)> r1(realpath(path1, nullptr), &free);
    std::unique_ptr<char, decltype(&free)> r2(realpath(path2, nullptr), &free);
    return r1 && r2 && !strcmp(r1.get(), r2.get());
}

bool QoreModuleManager::isSearchedModulePath(const char* path, const char* feature,
        const std::set<std::string>* variant_missing) const {
    std::string dir;
    std::string found = findTrustedModule(feature, &dir, true);
    if (found.empty()) {
        return false;
    }
    if (variant_missing) {
        return qore_module_paths_are_same(path, optionalModuleVariantPath(found.c_str(), *variant_missing).c_str());
    }
    if (qore_module_paths_are_same(path, found.c_str())) {
        return true;
    }
    // the source that the search loads in place of an AOT module that cannot be used, if it is in the same directory of
    // library code; a binary module with an API suffix has none, and a source in another directory is another file
    if (strcmp(q_basenameptr(found.c_str()), (std::string(feature) + ".qmod").c_str())) {
        return false;
    }
    QoreString source_path;
    bool separated = false;
    return qore_find_user_module_source(dir, feature, source_path, separated)
        && qore_module_paths_are_same(path, source_path.c_str());
}

bool QoreModuleManager::isLibraryModuleLoad(const char* path, const char* feature, std::string& load_path,
        const QoreModuleFoundIn* found_in, bool& library_file, bool& searched,
        const std::set<std::string>* variant_missing) const {
    searched = false;
    library_file = isTrustedModuleLocation(path, &load_path, found_in);
    if (!library_file || found_in) {
        return library_file;
    }
    // the path judged is the one that the module is loaded from, so a link that is changed meanwhile has no effect
    searched = isSearchedModulePath(load_path.c_str(), feature, variant_missing);
    if (searched) {
        return true;
    }
    // any other file beneath a directory of library code: the choice of the code that gives the path.  A parse
    // directive of a restricted target Program is that Program's own (qore#7908)
    if (qore_module_path_is_target_directive_choice()) {
        library_file = false;
        return false;
    }
    // a dependency of a library AOT module is required by the library module's code, not by the code that loads it
    if (qore_module_next_load_is_library_aot_dependency(feature)) {
        return true;
    }
    // only sandboxed code is restricted from it: code that a trusted (governed) sandbox governs, and code that only
    // parse options restrict, load it as trusted code does
    return !qore_module_path_chooser_is_restricted(qore_directive_load_pgm);
}

int QoreModuleManager::checkShadowingLoad(ExceptionSink& xsink, const char* path, const char* feature,
        bool trusted, bool& tenant_chosen, QoreSandboxManager*& owner, qore_program_id_t& owner_pgm_id,
        qore_shadow_load_e kind, const QoreModuleFoundIn* found_in, bool library_file) const {
    tenant_chosen = false;
    owner = nullptr;
    owner_pgm_id = QORE_NO_PROGRAM_ID;
    if (trusted) {
        return 0;
    }
    // a dependency of a library AOT module loaded before the module's initialization is required by the module's
    // compiled code, from the directories of the module's own path scope, not chosen by the code that loads the
    // library module: it is not that code's choice, as the module's own source would load it with its own Program
    // (qore#6874)
    if (kind == QSL_LOAD && qore_module_next_load_is_library_aot_dependency(feature)) {
        return 0;
    }
    // any manager, also a trusted (governed) one, as for process-wide registrations (qore#7737, qore#7745): a module
    // that replaces a module of the module path, or that a governed loader chose, carries the loader's manager (its
    // interrupts, limits and isolation domain) to every later user of the module; so does code with restrictions on
    // the call stack below the code that loads the module (qore_caller_is_untrusted_module_loader(), qore#7860)
    const bool untrusted = qore_caller_is_untrusted_module_loader();
    // trusted code that parses code in a restricted Program or loads a module into it is the loader, but the module
    // search for a name in a directory that code that is not trusted added to the module path (never a directory of
    // library code, see isTrustedModulePath()) is that code's choice: such a module cannot replace the library module
    // of the name either, and one with a name of its own is that code's own, used only by the target Program, as
    // for a load by that code itself (qore#7908); so is a module that a parse directive of the target's source
    // requests by its path; a module that trusted code loads into the target by its path is the trusted loader's
    const bool target_choice = !untrusted && kind == QSL_LOAD
        && (found_in ? found_in->tenant_path && qore_switch_target_is_untrusted_module_loader()
            : qore_module_path_is_target_directive_choice());
    // a file in a directory of library code that sandboxed code chose (see isLibraryModuleLoad())
    const bool library_file_choice = library_file && kind == QSL_LOAD;
    if (!untrusted && !target_choice && !library_file_choice) {
        return 0;
    }
    // a private module is registered under a name of its own, which no other code requests
    std::string library = kind == QSL_PRIVATE_CONTAINER ? std::string() : findTrustedModule(feature);
    if (!library.empty() && kind == QSL_CONTAINER) {
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(feature), "cannot load module '%s' into a "
            "Program container: code that a sandbox governs or whose functional domains are restricted cannot load "
            "a module into a Program container of its own under the name of module '%s' in the module path, which it "
            "would replace for every later user; load it into a private container instead", feature,
            qore_msg_path(library.c_str()).c_str());
        return -1;
    }
    if (!library.empty() && library_file_choice) {
        // the module search does not load this file for the name
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(feature), "cannot load module '%s' from "
            "path '%s': the module search loads module '%s' for this name, and code that a sandbox governs cannot "
            "load another file of the module path under it, which would replace the module for every later user; "
            "load the module by its name '%s', or give the file another name", feature, qore_msg_path(path).c_str(),
            qore_msg_path(library.c_str()).c_str(), feature);
        return -1;
    }
    if (!library.empty()) {
        // where the module comes from, as the module is judged not library code (see isTrustedModulePath()): a
        // directory that the code added to its own module path and a path that a parse directive of a restricted
        // target gives are its choice wherever they point, also when that is a directory of the module path or
        // another spelling of one (qore#7908); any other path that is not library code is outside the module path
        const char* where = (found_in && found_in->tenant_path)
            ? "from a module directory that it added to its module path itself"
            : ((!found_in && qore_module_path_is_target_directive_choice())
                ? "by a path that a parse directive of its own gives"
                : "outside the module path");
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(feature), "cannot load module '%s' from "
            "path '%s': code that a sandbox governs or whose functional domains are restricted cannot load a module "
            "%s under the name of module '%s' in the module path, which it would replace for every later user",
            feature, qore_msg_path(path).c_str(), where, qore_msg_path(library.c_str()).c_str());
        return -1;
    }
    tenant_chosen = true;
    owner = qore_caller_sandbox_ref();
    // code with no sandbox is told apart by its Program: for the target of a parse or module load in another Program,
    // the target, which is the current Program
    if (!owner) {
        owner_pgm_id = qore_caller_owner_program_id();
    }
    return 0;
}

bool QoreModuleManager::mayUseTenantModule(const QoreAbstractModule& mi, const QoreProgram* pgm) {
    assert(mi.isTenantChosen());
    // library code does not bind to a module that a tenant chose, whoever loaded it, when it is initialized or later
    // (a module loaded into a library module's Program at run time is used by every caller)
    // the same classification as checkShadowingLoad(), which decides whether a module is tenant-chosen: also for a
    // restricted target Program of a parse or module load in another Program, the current Program (qore#7908)
    if (!qore_caller_or_switch_target_is_untrusted_module_loader() || qore_module_init_library()
        || (pgm && qore_program_private::get(*const_cast<QoreProgram*>(pgm))->library_module)) {
        return false;
    }
    ReferenceHolder<QoreSandboxManager> sm(qore_caller_sandbox_ref(), nullptr);
    if (sm.operator->() != mi.tenantOwner()) {
        return false;
    }
    return sm || qore_caller_owner_program_id() == mi.tenantOwnerProgramId();
}

//! Gives a source module's Program the sandbox manager of the Program loading it, unless the module is library code
/** A module from a trusted module directory (see QoreModuleManager::isTrustedModulePath()) is initialized with no
    sandbox provenance, and every later call into it is governed by its caller; any other module, which a caller chose
    by path or through its own module paths, is governed by the sandbox of the Program that loads it first
*/
static void inherit_module_sandbox_manager(QoreProgram& module_pgm, QoreProgram* parent_pgm, bool trusted) {
    if (trusted || !parent_pgm || &module_pgm == parent_pgm) {
        return;
    }
    qore_program_private* parent = qore_program_private::get(*parent_pgm);
    // the loading Program's own manager
    QoreSandboxManager* sm = parent->getOwnSandboxManagerRef();
    // loaded by library code for code that is not trusted: governed by the sandbox of that code
    if (!sm) {
        sm = qore_module_init_lift_manager_ref();
    }
    // a Program with no manager of its own that keeps the sandbox of a sandboxed caller without its policy (one that
    // trusted code created in a system-policy capability or under a policy barrier for that caller) gives the module
    // that same sandbox: the module is governed as the Program's code is, with the caller's limits and its other
    // restrictions, but no policy that the Program does not have (qore#6311); any other Program gives the module a
    // manager of its own below, as before (the reflection privileges of a module Program depend on it)
    if (!sm) {
        QoreSandboxManager* creator;
        QoreSandboxManager* creator_policy;
        parent->getCreatorSandboxRefs(creator, creator_policy);
        ReferenceHolder<QoreSandboxManager> creator_holder(creator, nullptr);
        ReferenceHolder<QoreSandboxManager> creator_policy_holder(creator_policy, nullptr);
        if (creator && !creator_policy) {
            // the sandbox of the code that loads the module, resolved as for a Program that it creates (its policy
            // outside a grant): a sandboxed caller that loads a module of its choice into such a Program outside the
            // capability (one that leaked to it) does not get a module without its policy; the module Program's
            // constructor adds it too for a caller that it sees, which a load barrier can hide
            QoreSandboxManager* all = nullptr;
            QoreSandboxManager* policy = nullptr;
            if (qore_caller_is_sandboxed()) {
                qore_caller_sandbox_refs(all, policy);
            }
            ReferenceHolder<QoreSandboxManager> all_holder(all, nullptr);
            ReferenceHolder<QoreSandboxManager> policy_holder(policy, nullptr);
            // marked before the managers are added: a failed addition leaves a sandboxed module, never a trusted one
            qore_program_mark_sandboxed(module_pgm);
            qore_program_private* mp = qore_program_private::get(module_pgm);
            mp->addCreatorSandbox(creator, nullptr);
            if (all || policy) {
                mp->addCreatorSandbox(all, policy);
            }
            return;
        }
    }
    // a module that sandboxed code chose, loaded into a Program that has no manager (Program::loadModule() on a
    // Program that it was handed, or trusted code that it called), has the sandbox of that code, as when it loads the
    // module into its own Program; the tenant chose the path (see checkShadowingLoad()) (issue #5659)
    const bool sandboxed_caller = qore_caller_is_sandboxed();
    if (!sm && sandboxed_caller) {
        sm = qore_caller_sandbox_ref();
    }
    // the manager of a module's Program is that of code that is sandboxed already, whose activation reopened the
    // closed standard descriptors (QoreProgram::setSandboxManager(); qore#8347)
    qore_program_private::get(module_pgm)->setOwnSandboxManager(sm, false, false);
    // a module that a sandboxed Program without a manager of its own (one that sandboxed code created), or a
    // sandboxed caller, chose is sandboxed as well; its code is governed by the sandbox of its callers
    if (sandboxed_caller || qore_program_is_sandboxed(parent_pgm)) {
        qore_program_mark_sandboxed(module_pgm);
    }
    if (sm) {
        sm->deref(nullptr);
    }
}

void QoreModuleManager::setModuleOwnerProgram(QoreProgram& module_pgm, const char* feature) const {
    const QoreModuleLoadFrame* f = module_load_frame;
    if (f && feature && !strcmp(f->feature, feature)) {
        qore_program_private::get(module_pgm)->module_owner_pgm_id = f->code_pgm_id;
    }
}

void QoreModuleManager::inheritAOTModuleSandbox(QoreProgram& module_pgm, QoreProgram* loader_pgm,
        const char* feature, const char* path) const {
    // whether the module is library code was decided when its load started (every load by the module manager,
    // also the registration of a statically linked module, records it), as for a source module and as addModule()
    // records it on the module; a module initialized outside a load by the module manager (an init function called
    // directly) is judged by the path it was initialized with
    // a dependency of a library AOT module loaded before that module's initialization is not given the manager of
    // the code loading the library module either (see loadSeparatedModule(); qore#6874)
    const QoreModuleLoadFrame* f = module_load_frame;
    const bool trusted = (f && feature && !strcmp(f->feature, feature))
        ? (f->trusted || qore_module_load_is_own_library_aot_dependency(feature)) : isTrustedModulePath(path);
    inherit_module_sandbox_manager(module_pgm, loader_pgm, trusted);
}

//! Returns the parse options of the Program loading a user module that the module inherits
/** A module is parsed with the restrictions and permissions of the Program loading it, but not with the options that
    only select language behavior (QoreParseOptions::FREE_OPTIONS), which would change what the module's own code
    means, nor with the ones the caller handles itself (\a exclude).  The full-width mask is required: the complement
    of a legacy integer mask has an empty high word and would drop every extended option.
*/
static QoreParseOptions get_inherited_module_parse_options(const QoreParseOptions& parent_po,
        const QoreParseOptions& exclude) {
    return parent_po & ~(QoreParseOptions::FREE_OPTIONS | exclude);
}

QoreParseOptions qore_get_inherited_module_parse_options(const QoreParseOptions& parent_po,
        const QoreParseOptions& exclude) {
    return get_inherited_module_parse_options(parent_po, exclude);
}

//! The restrictions that the code of an AOT module gives the dependency that is being loaded for it (qore#6406)
/** A module's source loads the modules it requires with its own Program, whose restrictions they inherit; an AOT
    module's dependencies are loaded before its initialization creates its Program, with the Program loading the
    module, so the restrictions that its code had at each directive, which it records
    (QoreAOTModuleFileInfo::dependency_restrictions), are added to those they inherit while they load, and to those of
    the modules that they load in turn; see QoreModuleDependencyRestrictionHelper
*/
static thread_local QoreParseOptions qore_module_dependency_restrictions;

//! the load frame of the library AOT module whose dependencies this thread loads before the module's initialization
/** The Program given for the load of such a dependency (the one loading the module, for the module search path) is not
    the code that requires the dependency: the library module's code is, which inherits no options from the Program
    loading it (qore#6874).  A dependency loaded in its scope inherits only the restrictions that the module's code
    gave it at its directive (qore_module_dependency_restrictions); see qore_module_load_is_library_aot_dependency()
*/
static thread_local const QoreModuleLoadFrame* library_aot_dependency_parent = nullptr;
//! the feature name of the dependency of the library AOT module whose load is in progress (see
//! library_aot_dependency_parent): only that load is marked, not another load directly beneath the module's frame
static thread_local std::string library_aot_dependency_feature;

//! returns true if the load in progress in this thread is the load of a dependency of a library AOT module before the
//! module's initialization: its own load, not a load that it makes (see library_aot_dependency_parent)
static bool qore_module_load_is_library_aot_dependency() {
    const QoreModuleLoadFrame* f = module_load_frame;
    return f && library_aot_dependency_parent && f->prev == library_aot_dependency_parent && f->feature
        && library_aot_dependency_feature == f->feature;
}

namespace {
//! Marks the loads of the dependencies of a library AOT module before its initialization (qore#6874)
class QoreLibraryAOTDependencyHelper {
public:
    //! marks them if the module whose load is the current load frame is library code, or is itself such a dependency
    //! of a library AOT module: its own dependencies are then required by code that inherits nothing from the Program
    //! given for their module search path either
    QoreLibraryAOTDependencyHelper() : old(library_aot_dependency_parent) {
        if (qore_module_load_has_own_options() || qore_module_load_is_library_aot_dependency()) {
            library_aot_dependency_parent = module_load_frame;
        }
    }

    ~QoreLibraryAOTDependencyHelper() {
        library_aot_dependency_parent = old;
    }

    QoreLibraryAOTDependencyHelper(const QoreLibraryAOTDependencyHelper&) = delete;
    QoreLibraryAOTDependencyHelper& operator=(const QoreLibraryAOTDependencyHelper&) = delete;

private:
    const QoreModuleLoadFrame* old;
};

//! Sets the feature name of the dependency of a library AOT module that is loaded in its scope (see
//! library_aot_dependency_feature)
class QoreLibraryAOTDependencyFeatureHelper {
public:
    QoreLibraryAOTDependencyFeatureHelper(const char* feature) {
        // the new name is copied before anything is changed: a failed allocation changes nothing
        std::string new_feature(feature ? feature : "");
        old.swap(library_aot_dependency_feature);
        library_aot_dependency_feature.swap(new_feature);
    }

    ~QoreLibraryAOTDependencyFeatureHelper() {
        library_aot_dependency_feature.swap(old);
    }

    QoreLibraryAOTDependencyFeatureHelper(const QoreLibraryAOTDependencyFeatureHelper&) = delete;
    QoreLibraryAOTDependencyFeatureHelper& operator=(const QoreLibraryAOTDependencyFeatureHelper&) = delete;

private:
    std::string old;
};

//! The scope of the load of a library module: the modules that it loads inherit nothing from the code loading it
/** A library module's own options do not depend on the Program loading it (qore#6874), so neither do those of the
    modules that its code requires: the restrictions that the code of an AOT module loading it gave it at its directive
    (qore_module_dependency_restrictions) do not apply to the modules that it loads in turn
*/
class QoreLibraryModuleLoadScope {
public:
    //! @param library true if the module being loaded is library code (see qore_module_load_is_library())
    QoreLibraryModuleLoadScope(bool library) : old(qore_module_dependency_restrictions), set(library) {
        if (set) {
            qore_module_dependency_restrictions = QoreParseOptions();
        }
    }

    ~QoreLibraryModuleLoadScope() {
        if (set) {
            qore_module_dependency_restrictions = old;
        }
    }

    QoreLibraryModuleLoadScope(const QoreLibraryModuleLoadScope&) = delete;
    QoreLibraryModuleLoadScope& operator=(const QoreLibraryModuleLoadScope&) = delete;

private:
    QoreParseOptions old;
    bool set;
};
} // anonymous namespace

//! Adds restrictions that the modules loaded in its scope inherit (see qore_module_dependency_restrictions)
class QoreModuleDependencyRestrictionHelper {
public:
    /** @param restrictions the restrictions that the code of the module gives the dependency
        @param relief the domains that the module's header removes from the restrictions of its own Program for the
        dependency, as library code (qore#6351): the dependency inherits neither these restrictions of the modules
        loading it nor those that the module's code recorded with them (see QoreAOTDependencyReliefHelper)
    */
    DLLLOCAL QoreModuleDependencyRestrictionHelper(const QoreParseOptions& restrictions, int64 relief = 0)
            : old(qore_module_dependency_restrictions) {
        qore_module_dependency_restrictions = (old | restrictions) & ~QoreParseOptions(relief);
    }

    DLLLOCAL ~QoreModuleDependencyRestrictionHelper() {
        qore_module_dependency_restrictions = old;
    }

    QoreModuleDependencyRestrictionHelper(const QoreModuleDependencyRestrictionHelper&) = delete;
    QoreModuleDependencyRestrictionHelper& operator=(const QoreModuleDependencyRestrictionHelper&) = delete;

private:
    QoreParseOptions old;
};

//! the domains that one dependency of an AOT module loaded as library code does not inherit as restrictions from the
//! Program loading the module in this thread, while the dependency is loaded before the module's initialization:
//! those that the module declares (qore#6351)
/** The relief applies only to the load of that dependency itself (see aot_dependency_relief_applies()): the load
    whose frame is a direct child of \c aot_dependency_relief_parent (the frame of the AOT module whose dependency it
    is) and has the dependency's feature name.  Any other load that the Program's code makes while the dependency is
    loaded (a callback or a constant of the dependency that runs the Program's code, for example) is nested in the
    dependency's frame, or has another name, and inherits the Program's restrictions in full, as when the module's
    source is loaded
*/
static thread_local const QoreProgram* aot_dependency_relief_pgm = nullptr;
static thread_local int64 aot_dependency_relief_dom = 0;
//! the load frame of the AOT module whose dependency is relieved (see aot_dependency_relief_pgm)
static thread_local const QoreModuleLoadFrame* aot_dependency_relief_parent = nullptr;
//! the feature name of the dependency that is relieved (see aot_dependency_relief_pgm)
static thread_local std::string aot_dependency_relief_feature;

//! returns true if the relief set for the Program loading an AOT module applies to the load with frame \a f: the
//! load of the dependency that it was set for, not another load in it or beside it (qore#6351)
static bool aot_dependency_relief_applies(const QoreModuleLoadFrame* f) {
    return f && aot_dependency_relief_pgm && f->prev == aot_dependency_relief_parent && f->feature
        && aot_dependency_relief_feature == f->feature;
}

//! removes domains from the restrictions that a dependency of an AOT module inherits from the Program loading the
//! module while the dependency is loaded before the module's initialization (qore#6351)
/** The domains are added to those of the AOT module whose dependencies this thread loads with the same Program, if
    the module is itself a dependency that is relieved: a module that requires another after its header, which
    requires a third one after its own, loads the third one with the domains of both headers removed, as their source
    modules do.  The module's own initialization runs outside the helper: its code before its header has the
    restrictions of the loading code.  The relief applies only to the load of the dependency (see
    aot_dependency_relief_applies()).  Local to this file, as the load frames are (QoreModuleLoadFrame).
*/
namespace {
class QoreAOTDependencyReliefHelper {
public:
    //! sets the relief for the load of dependency \a feature of the AOT module whose load is the current load frame,
    //! by \a pgm: the relief in effect for the module's own load without \a remove (the domains that the module
    //! restricts itself), with \a dom (the domains it declares, for a dependency it requires after its header)
    QoreAOTDependencyReliefHelper(const QoreProgram* pgm, const std::string& feature, int64 dom, int64 remove = 0);
    ~QoreAOTDependencyReliefHelper();

    QoreAOTDependencyReliefHelper(const QoreAOTDependencyReliefHelper&) = delete;
    QoreAOTDependencyReliefHelper& operator=(const QoreAOTDependencyReliefHelper&) = delete;

private:
    const QoreProgram* old_pgm;
    int64 old_dom;
    const QoreModuleLoadFrame* old_parent;
    std::string old_feature;
    bool set = false;
};

QoreAOTDependencyReliefHelper::QoreAOTDependencyReliefHelper(const QoreProgram* pgm, const std::string& feature,
        int64 dom, int64 remove)
        : old_pgm(aot_dependency_relief_pgm), old_dom(aot_dependency_relief_dom),
        old_parent(aot_dependency_relief_parent) {
    if (pgm) {
        // the new feature name is copied before anything is changed: a failed allocation changes nothing
        std::string new_feature(feature);
        // the relief in effect for the module's own load, if it is a relieved dependency of a module loading it with
        // the same Program
        int64 base = (pgm == old_pgm && aot_dependency_relief_applies(module_load_frame)) ? old_dom : 0;
        aot_dependency_relief_dom = (base & ~remove) | dom;
        aot_dependency_relief_pgm = pgm;
        aot_dependency_relief_parent = module_load_frame;
        old_feature.swap(aot_dependency_relief_feature);
        aot_dependency_relief_feature.swap(new_feature);
        set = true;
    }
}

QoreAOTDependencyReliefHelper::~QoreAOTDependencyReliefHelper() {
    if (set) {
        aot_dependency_relief_pgm = old_pgm;
        aot_dependency_relief_dom = old_dom;
        aot_dependency_relief_parent = old_parent;
        aot_dependency_relief_feature.swap(old_feature);
    }
}
} // anonymous namespace

//! Returns the parse options a user module loaded by a Program inherits from it, with a parse option mask applied
/** PO_ENABLE_DEBUG is inherited only from a Program that may control the process; the mask, which holds only
    restrictions (QoreModuleParseOptionMask::maskable()), strips restrictions from the inherited options and adds
    restrictions to them, also when there is no loading Program.  A library module (qore_module_load_is_library())
    inherits only PO_ENABLE_DEBUG: its code has its own options, whatever Program loads it first (qore#6874).

    @param p the Program loading the module, if any
    @param exclude the options the module does not inherit
    @param mask the module parse option mask
    @param added if not nullptr, receives the restrictions that the mask adds and that are not inherited
    @param target the Program container that the API provides for the module, if any
    @param own_frame false if the innermost load frame of the thread is not known to be the module's own load: the
    module is then not treated as library code, nor as a dependency of a library AOT module (fails closed)
*/
static QoreParseOptions get_masked_module_parse_options(QoreProgram* p, const QoreParseOptions& exclude,
        const QoreModuleParseOptionMask& mask, QoreParseOptions* added = nullptr, const QoreProgram* target = nullptr,
        bool own_frame = true) {
    // a library module is parsed and initialized with its own options, whatever Program loads it, so that it is the
    // same module for every Program that it is given to, whichever loads it first: the restrictions of the loading
    // code apply to that code's own calls into the module (the functional domains that the module's code declares are
    // checked against the calling code: qore#5803, qore#6337), not to the module's code (qore#6874); a module loaded
    // into a Program container that the API provides for it (\a target) keeps the previous rule: the host chose the
    // container for the module, whose options are those of the container or of the Program loading it
    const bool library = own_frame && qore_module_load_has_own_options() && !target;
    // a dependency of a library AOT module loaded before the module's initialization is required by the module's code,
    // not by the Program given (the one loading the module): it inherits only what the module's code gave it at its
    // directive (qore_module_dependency_restrictions), as when the module's source loads it with its own Program
    const bool own_loader_ignored = library
        || (own_frame && qore_module_load_is_library_aot_dependency() && !target);
    QoreParseOptions inherited;
    if (p && own_loader_ignored) {
        // PO_ENABLE_DEBUG, which enables assertions and debug statements and restricts nothing, is still inherited from
        // a parent that may control the process (there is no \a target here)
        QoreParseOptions parent_po = p->getParseOptions();
        if ((parent_po & PO_ENABLE_DEBUG) && !(parent_po & PO_NO_PROCESS_CONTROL)) {
            inherited |= PO_ENABLE_DEBUG;
        }
    } else if (p) {
        // the options that replace the Program's own options of \a target are computed from its own options, not
        // from the scoped options of a parse of it in this thread (issue #6207)
        QoreParseOptions parent_po = p == target
            ? qore_program_private::getSharedParseOptions(*p)
            : p->getParseOptions();
        // a dependency of an AOT module loaded as library code before the module's initialization inherits the
        // restrictions without the domains that the module declares, as a dependency of its source does, which its
        // Program loads after its header has removed them (qore#6351); only the dependency's own load, whose frame is
        // the current one: not another load that the Program's code makes meanwhile
        if (p == aot_dependency_relief_pgm && aot_dependency_relief_applies(module_load_frame)) {
            parent_po &= ~QoreParseOptions(aot_dependency_relief_dom);
        }
        // PO_ENABLE_DEBUG is not propagated automatically: only from a parent that may control the process
        inherited = get_inherited_module_parse_options(parent_po, exclude | PO_ENABLE_DEBUG);
        if ((parent_po & PO_ENABLE_DEBUG) && !(parent_po & PO_NO_PROCESS_CONTROL)) {
            inherited |= PO_ENABLE_DEBUG;
        }
    }
    // the restrictions of the code of an AOT module whose dependency is being loaded (qore#6406), which a library
    // module does not inherit either
    if (!library) {
        inherited |= qore_module_dependency_restrictions;
    }
    if (added) {
        *added = mask.add & ~(inherited & ~mask.strip);
    }
    return mask.apply(inherited);
}

//! Clears the record of the restrictions that a module parse option mask added to a module's Program when the parse of
//! the module's code ends, successfully or not
/** The record is only used to name the mask in the errors of the module's own directives (see
    qore_program_private_base::parseCheckModernConflict()); code parsed into the Program later is not the module's
    code under the mask
*/
//! gives the restrictions that the Program of a module that is not library code takes and locks (qore#7860)
/** The source of a module that is not library code (one that its loader chose by path, source text, or a module
    found outside the trusted module directories) is the loader's code: its Program takes the functional-domain
    restrictions of the code on the call stack, which no module parse option mask strips, also when it is a container
    Program that other code created; a library module is initialized under a module initialization barrier, where
    the code that loads it is not looked at, and has its own options with the masks applied (qore#6874)

    @param trusted true for library code, which takes none
    @param restrictions set to the restrictions
    @param positive set to the positive options that every Program whose restrictions count has (see
    q_module_strip_caller_capabilities())
    @param xsink the exception if the calling code cannot be resolved (fails closed)

    @return 0 for success, -1 if an exception was raised
*/
static int q_module_caller_restrictions(bool trusted, QoreParseOptions& restrictions, QoreParseOptions& positive,
        ExceptionSink& xsink) {
    restrictions = QoreParseOptions();
    positive = QoreParseOptions();
    if (trusted) {
        return 0;
    }
    bool lock;
    if (qore_caller_program_creation_restrictions(restrictions, lock, positive)) {
        xsink.raiseException("PROGRAM-ERROR", "the restrictions of the code that loads a module could not be "
            "resolved, so the module cannot be loaded");
        return -1;
    }
    return 0;
}

//! gives the Program of a module that is not library code the restrictions of the code on the call stack, locked
/** Only the restrictions are locked: the module's own code keeps the positive options that change only its syntax,
    unless the Program was locked before it was given to the loader (\a was_locked)
*/
static void q_module_lock_caller_restrictions(QoreProgram& mpgm, const QoreParseOptions& restrictions,
        bool was_locked) {
    qore_program_private::lockModuleCallerRestrictions(mpgm, restrictions, was_locked);
}

//! removes the positive options that give capabilities that the restricted code on the call stack does not have
//! from \a po, the options of the Program of a module that is not library code (qore#8119, qore#7860)
/** The module's Program does not get a capability from the Program that it takes its options from (library code
    that restricted code calls, or a container) that the restricted code lacks, as a Program that restricted code
    creates does not get the positive options that its creator lacks (see
    qore_program_private_base::restrictForCreator()): of the positive options that the lock of the module's Program
    refuses its own code (all but those in moduleLockMaySet(), which change only syntax), only those that every
    Program whose restrictions count has (\a positive) are kept; a restriction that comes from code that is not one
    Program keeps none (see qore_caller_program_creation_restrictions())

    @param po the options of the module's Program
    @param restrictions the restrictions of the code on the call stack; nothing is removed if there are none
    @param positive the positive options that every Program whose restrictions count has
*/
static void q_module_strip_caller_capabilities(QoreParseOptions& po, const QoreParseOptions& restrictions,
        const QoreParseOptions& positive) {
    if (restrictions) {
        po &= ~(QoreParseOptions::POSITIVE_OPTIONS & ~qore_program_private::moduleLockMaySet() & ~positive);
    }
}

class QoreModuleMaskAddedClearHelper {
public:
    DLLLOCAL QoreModuleMaskAddedClearHelper(QoreProgram* pgm) : pgm(pgm) {
    }

    DLLLOCAL ~QoreModuleMaskAddedClearHelper() {
        qore_program_private::setModuleMaskAddedParseOptions(*pgm, QoreParseOptions());
    }

    QoreModuleMaskAddedClearHelper(const QoreModuleMaskAddedClearHelper&) = delete;
    QoreModuleMaskAddedClearHelper& operator=(const QoreModuleMaskAddedClearHelper&) = delete;

private:
    QoreProgram* pgm;
};

//! returns true if the innermost module load in this thread is the load of \a feature
static bool qore_module_load_is_own(const char* feature) {
    const QoreModuleLoadFrame* f = module_load_frame;
    return f && feature && f->feature && !strcmp(f->feature, feature);
}

bool qore_module_load_is_own_library_load(const char* feature) {
    return qore_module_load_is_own(feature) && qore_module_load_has_own_options();
}

static bool qore_module_next_load_is_library_aot_dependency(const char* feature) {
    // the load frame of the dependency is not pushed yet: the innermost one is that of the library AOT module whose
    // dependencies are being loaded, and the feature is that of the dependency being loaded
    return feature && library_aot_dependency_parent && module_load_frame == library_aot_dependency_parent
        && library_aot_dependency_feature == feature;
}

bool qore_module_load_is_own_library_aot_dependency(const char* feature) {
    return qore_module_load_is_own(feature) && qore_module_load_is_library_aot_dependency();
}

QoreParseOptions qore_get_masked_module_parse_options(QoreProgram* p, const QoreParseOptions& exclude,
        const QoreModuleParseOptionMask& mask, const char* feature) {
    // the module is library code, or a dependency of a library AOT module, only if the innermost load in this thread
    // is its own: an initialization outside its load (an init function called directly by native code, possibly while
    // another module is being loaded) inherits the restrictions of the loading Program (qore#6874)
    return get_masked_module_parse_options(p, exclude, mask, nullptr, nullptr, qore_module_load_is_own(feature));
}

QoreAbstractModule* QoreModuleManager::loadSeparatedModule(ExceptionSink& xsink, ExceptionSink& wsink,
        const char* path, const char* feature, QoreProgram* pgm, bool reexport, QoreProgram* mpgm,
        QoreProgram* path_pgm, unsigned load_opt, int warning_mask, const QoreModuleFoundIn* found_in) {
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    // a module Program that is not handed on is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<ReferenceHolder<QoreProgram>> pholder_release(pholder);
    assert(feature);
    printd(5, "QoreModuleManager::loadSeparatedModule() path: %s, feature: %s, pgm: %p, reexport: %d, mpgm: %p, "
        "path_pgm: %p, load_opt: %d warning_mask: %d\n", path, feature, pgm, reexport, mpgm, path_pgm,
        load_opt, warning_mask);

    // checked as by the other module loaders, before anything is read
    if (checkBlacklist(xsink, feature)) {
        return nullptr;
    }

    if (module_load_check(feature)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; recursive module dependency "
            "detected", feature);
        return nullptr;
    }
    ON_BLOCK_EXIT(module_load_clear, feature);

    // a library module that code that is not trusted loads into a Program container of its own is parsed and
    // initialized with the container's code and parse defines: it is not library code
    // any manager, also a trusted (governed) one, as for process-wide registrations (qore#7737, qore#7745): a module
    // that replaces a module of the module path, or that a governed loader chose, carries the loader's manager (its
    // interrupts, limits and isolation domain) to every later user of the module
    const bool untrusted_container = mpgm && qore_caller_is_untrusted_module_loader();
    // a module from the process-wide module path is library code: it is initialized with no sandbox provenance
    std::string trusted_path;
    // a module in a directory of library code is read as library code, also into a container (qore#7518)
    bool sep_library_file;
    // whether the path leads to the module that the search for the name loads
    bool searched;
    const bool library_load = isLibraryModuleLoad(path, feature, trusted_path, found_in, sep_library_file, searched);
    const bool trusted = !untrusted_container && library_load;
    // a trusted build of library code loads only library code: the walk of the restrictions of the calling code stops
    // at its barrier, so it would add none to a module that is not library code (qore#7860)
    if (!trusted && qore_runtime_in_library_trusted_build()) {
        xsink.raiseException("MODULE-LOAD-ERROR", "module '%s' is not library code, so it cannot be loaded in a "
            "trusted build of library code", feature ? qore_msg_text(feature).c_str() : qore_msg_path(path).c_str());
        return nullptr;
    }
    // the files that were found to be library code are the files that are read; the module keeps the path that it was
    // found by in a directory of the process-wide module path (its script path, its file names and its errors are those
    // of that path), and otherwise the canonical path judged (qore#7319)
    const char* open_path = sep_library_file ? trusted_path.c_str() : path;
    if (trusted && !(found_in && found_in->process_path)) {
        path = open_path;
    }
    // code that is not trusted cannot replace a library module with a module from elsewhere, nor with one in a
    // container of its own; a private module has a name of its own
    bool tenant_chosen;
    QoreSandboxManager* owner;
    qore_program_id_t owner_pgm_id;
    if (checkShadowingLoad(xsink, path, feature, trusted, tenant_chosen, owner, owner_pgm_id,
            untrusted_container ? ((load_opt & QMLO_PRIVATE) ? QSL_PRIVATE_CONTAINER : QSL_CONTAINER) : QSL_LOAD,
            found_in, sep_library_file)) {
        return nullptr;
    }
    // recorded on the module when it is registered
    QoreModuleLoadFrameHelper load_frame(feature, trusted, tenant_chosen, owner, owner_pgm_id);
    // whether the module is parsed with its own options (qore#6874), decided before the barrier below hides the loader
    const bool own_options = qore_module_load_gets_own_options(trusted, found_in, searched);
    load_frame.setOwnOptions(own_options);
    // the modules that a library module requires inherit nothing from the code loading it (qore#6874); a module loaded
    // into a Program container keeps the previous rule (see get_masked_module_parse_options())
    QoreLibraryModuleLoadScope library_scope(own_options && !mpgm);
    // a library module loaded into a container reads its resources beneath its directory
    if (sep_library_file && !trusted) {
        load_frame.setLibraryRoot(trusted_path.c_str());
    }
    // library code loaded by code that is not trusted does not take what that code chose (see below); checked before
    // the barrier is set
    // as checkShadowingLoad() (qore#7737); also code that trusted code loads it for: the restricted target of a
    // parse or module load in another Program (qore#7908)
    const bool untrusted_loader = trusted && qore_caller_or_switch_target_is_untrusted_module_loader();
    // a dependency of a library AOT module loaded before the module's initialization, outside a Program container:
    // required by the library module's compiled code, not by the code that loads the library module (qore#6874)
    const bool library_dependency = !trusted && !mpgm && qore_module_load_is_library_aot_dependency();
    // such a dependency that is not library code (not in the module path) runs, as the library module does, with no
    // restrictions and no sandbox of the code loading the library module, and is used by every caller: code that is
    // not trusted cannot have code that it did not choose either run so for it, unless it can load native code, which
    // no sandbox governs either, as the AOT image of such a dependency, which is refused to it otherwise (see
    // loadBinaryModuleFromPathIntern()); the library module can be loaded once code that may do so has loaded it
    // (qore#6874)
    if (library_dependency && !qore_caller_may_load_native_code()) {
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(feature), "cannot load module '%s' from "
            "path '%s', which a library AOT module requires: the module is not library code (it is not in the module "
            "path), and code that a sandbox governs or whose functional domains are restricted can have such a "
            "module loaded for a library module only where it can load native code", feature,
            qore_msg_path(path).c_str());
        return nullptr;
    }
    QoreModuleInitSandboxBarrierHelper init_barrier(trusted, library_dependency);
    if (init_barrier.failed()) {
        xsink.outOfMemory();
        return nullptr;
    }

    QoreParseCountContextHelper pcch;

    // Find the best program to inherit options from
    QoreProgram* p = pgm ? pgm : path_pgm;
    if (!p) {
        p = mpgm;
        if (!p) {
            p = getProgram();
        }
    }

    // parse options for the module: those inherited from the current program, if any, with the module parse option
    // mask applied, disabling style and types options already set with USER_MOD_PO
    const QoreModuleParseOptionMask load_mask = getLoadParseOptionMask();
    // the restrictions that the mask adds and that the module would not have without it
    QoreParseOptions mask_added;
    QoreParseOptions parseOptions = USER_MOD_PO
        | get_masked_module_parse_options(p, PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS, load_mask, &mask_added, mpgm);
    mask_added &= ~QoreParseOptions(USER_MOD_PO);

    QoreString modulePath(path);
    modulePath += QORE_DIR_SEP_STR;
    modulePath += feature;
    modulePath += ".qm";

    const char* td = p ? qore_program_ops(p).parseGetScriptDir() : nullptr;

    // a module that is not library code has the restrictions of the code on the call stack, locked (qore#7860); a
    // dependency of a library AOT module that is loaded before the module's initialization is required by the
    // module's compiled code, not by the code that loads the library module, and takes none of them, as its inherited
    // options do not (see get_masked_module_parse_options(); qore#6874); not one loaded into a Program container
    QoreParseOptions caller_restrictions;
    QoreParseOptions caller_positive;
    if (q_module_caller_restrictions(own_options || library_dependency, caller_restrictions, caller_positive,
            xsink)) {
        return nullptr;
    }
    parseOptions |= caller_restrictions;
    // and none of the capabilities of the Program that it takes its options from that that code lacks (qore#8119)
    q_module_strip_caller_capabilities(parseOptions, caller_restrictions, caller_positive);

    if (mpgm) {
        // a container Program that was locked before keeps its lock of all options
        const bool was_locked = qore_program_private::optionsLocked(*mpgm);
        qore_program_private::forceReplaceParseOptions(*mpgm, parseOptions);
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, was_locked);
        // the restrictions that the mask added, named in the error of a directive that conflicts with them
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
    } else {
        pholder = mpgm = new QoreProgram(parseOptions);
        // before the module's code is parsed and its requirements are loaded
        setModuleOwnerProgram(*mpgm, feature);
        // the only lock that the new Program can have is that of the same restrictions (qore#7860)
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, false);
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
        mpgm->setScriptPath(modulePath.c_str());
        // The module's Program has its own defines only (Qore's builtin defines and those that the module sets): not
        // those of the requiring Program, as when the module is loaded from its AOT .qmod (qore#5810).  It inherits
        // the reexport-marked symbol imports and the parent's %prepend-module-path / %append-module-path lists (see
        // qore_program_private::inheritModulePathLists), so the module's own nested %requires(reexport) dependencies
        // resolve against the same module search surface the importer established.
        if (trusted) {
            qore_program_private::get(*mpgm)->library_module = true;
            // the closures that its initialization creates can run as deferred module initialization (qore#6337)
            qore_module_init_set_program(mpgm);
        }
        if (p) {
            // library code loaded by code that is not trusted does not resolve its own dependencies, optional
            // dependencies and child modules through that code's module paths; a library module's own Program has only
            // library code's own
            const bool from_untrusted = untrusted_loader && !qore_program_private::get(*p)->library_module;
            // only trusted code can mark imports for re-export (see Program::importClass())
            qore_program_private::inheritParseImports(*mpgm, *p, &xsink);
            // library code that code that is not trusted loads takes only the directories that the host added, not
            // those that that code added (qore#7908)
            if (!library_dependency) {
                qore_program_private::inheritModulePathLists(*mpgm, *p, from_untrusted);
            }
        }
        if (library_dependency) {
            // a dependency of a library AOT module, which the library module's code requires, resolves its own
            // dependencies in the directories that it was found with (those of the library module's path scope, and
            // those of the Program given for the search, which is none for code that is not trusted): not in the
            // directories that the code loading the library module added itself, which would bind the library
            // module, which every caller uses, to modules of that code's choice (qore#6874, qore#7908)
            qore_program_private::inheritModulePathLists(*mpgm, path_pgm);
        }
    }
    // A source module has its own Program, so inherit the caller's sandbox manager explicitly.  This makes module
    // constant initialization subject to the caller's sandbox even though it does not execute through a normal
    // caller Program frame.  A narrowly-scoped exception in QoreSandboxManager permits read-only access to the
    // module's own resources while its module context is active.
    // nor a dependency of a library AOT module, which the library module's code requires, not the code that loads
    // the library module: it is shared by every caller of the library module, as the library module is, whose calls
    // into it are governed by their callers as calls into the library module are; it does not carry the manager of
    // the code that happened to load the library module first to them (qore#6874)
    inherit_module_sandbox_manager(*mpgm, p, trusted || library_dependency);
    // inherit execution mode from parent program
    // an explicitly requested mode applies to the module's Program as to a child Program (issue #5687); a module
    // loaded without a requesting Program takes the mode requested for the process
    qore_program_private::get(*mpgm)->inheritExecMode(p ? qore_program_private::get(*p) : nullptr);
    // issue #3592: must add feature first
    if (qore_program_private::get(*mpgm)->addUserFeature(feature)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; feature '%s' is already loaded in "
            "this Program container", qore_msg_path(path).c_str(), feature);
        return nullptr;
    }

    std::unique_ptr<QoreUserModule> userModule(new QoreUserModule(pholder.release(), td, modulePath.c_str(), feature,
        load_opt, warning_mask, path));
    // a module that fails to load is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<std::unique_ptr<QoreUserModule>> userModule_release(userModule);
    userModule->addParseOptionMask(load_mask);

    ModuleReExportHelper reExportHelper(userModule.get(), reexport);
    QoreUserModuleDefContextHelper qmd(feature, path, mpgm, xsink, QMRL_HELD);

    QoreString moduleOpenPath(open_path);
    moduleOpenPath += QORE_DIR_SEP_STR;
    moduleOpenPath += feature;
    moduleOpenPath += ".qm";
    std::string moduleCode;
    // the sources of a module that is not read as library code are read with the file-system policy of the code
    // that loads it: the files read are the files that the policy checked (qore#7518); a module read from a
    // directory of library code (also into a container) reads its own files as library code
    if (!sep_library_file && q_source_read_policy_applies()) {
        if (q_read_policy_checked_source(moduleOpenPath.c_str(), moduleCode, &xsink)) {
            if (!xsink) {
                int err = errno;
                xsink.raiseErrnoException("LOAD-MODULE-ERROR", err, "cannot read '%s'",
                    qore_msg_path(moduleOpenPath.c_str()).c_str());
            }
            xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
                qore_msg_path(path).c_str());
            return nullptr;
        }
    } else {
        moduleCode = QoreDir::get_file_content(moduleOpenPath.c_str());
    }

    // the module's sources are parsed from memory, so apply the default a file-based module gets from parseFile()
    if (qore_program_private::get(*userModule->getProgram())->applyModernSourceDefault(modulePath.c_str(), &xsink)) {
        xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
            qore_msg_path(path).c_str());
        return nullptr;
    }

    {
        ModuleLoadMapHelper mlmh(feature, xsink);
        // the module's own code is parsed under the mask in this block
        QoreModuleMaskAddedClearHelper mask_added_clear(userModule->getProgram());

        // issue #3212: warning sink; the warnings go to the caller's warning sink, as those of a single-file module
        // do (see loadUserModuleFromPath()), so that a module is accepted or refused the same in either form (#7324)
        qore_program_private::get(*userModule->getProgram())->parsePending(moduleCode, modulePath.c_str(), &xsink,
            &wsink, warning_mask);
        if (xsink) {
            xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
                qore_msg_path(path).c_str());
            return nullptr;
        }

        QoreDir moduleDir(&xsink, QCS_DEFAULT, open_path);
        // the directory of a library module is listed as library code, also in a container (qore#7518)
        ReferenceHolder<QoreListNode> fileList(sep_library_file ? list_library_module_sources(open_path, &xsink)
            : moduleDir.listModuleSources(&xsink), &xsink);
        if (xsink) {
            xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
                qore_msg_path(path).c_str());
            return nullptr;
        }
        int file_warning_mask = qore_program_private::getModuleFileWarningMask(userModule->getProgram());
        for (size_t i = 0; i < fileList->size(); ++i) {
            if (!(i % 10) && qore_check_cancel(&xsink, "module source parsing")) {
                return nullptr;
            }
            QoreString filePath(path);
            filePath += QORE_DIR_SEP_STR;
            QoreStringValueHelper file(fileList->retrieveEntry(i));
            filePath += file->c_str();
            QoreString fileOpenPath(open_path);
            fileOpenPath += QORE_DIR_SEP_STR;
            fileOpenPath += file->c_str();

            std::string fileCode;
            // each source file read is a file that the policy checked, also one that is a link (qore#7518)
            if (!sep_library_file && q_source_read_policy_applies()) {
                if (q_read_policy_checked_source(fileOpenPath.c_str(), fileCode, &xsink)) {
                    if (!xsink) {
                        int err = errno;
                        xsink.raiseErrnoException("LOAD-MODULE-ERROR", err, "cannot read '%s'",
                            qore_msg_path(fileOpenPath.c_str()).c_str());
                    }
                    xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
                        qore_msg_path(path).c_str());
                    return nullptr;
                }
            } else {
                fileCode = QoreDir::get_file_content(fileOpenPath);
            }
            qore_program_private::get(*userModule->getProgram())->parsePending(fileCode, filePath.c_str(), &xsink,
                &wsink, file_warning_mask);
            if (xsink) {
                xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
                    qore_msg_path(path).c_str());
                return nullptr;
            }
        }
        // the warnings found when the module is committed are reported as well, under the warning mask that the .qm
        // file left, as a single-file module's are under the mask that its file left: most of the QP_WARN_MODULES
        // warnings are found only then (#7324)
        userModule->getProgram()->parseCommit(&xsink, &wsink, file_warning_mask);
    }
    if (xsink) {
        xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
            qore_msg_path(path).c_str());

        return nullptr;
    }

    return setupUserModule(xsink, userModule, qmd, load_opt, warning_mask);
}

void ModuleManager::registerUserModuleFromSource(const char* name, const char* src, QoreProgram* pgm, ExceptionSink* xsink) {
    QMM.registerUserModuleFromSource(name, src, pgm, *xsink);
}

QoreStringNode* ModuleManager::parseLoadModule(const char* name, QoreProgram* pgm) {
    ExceptionSink xsink;

    if (!QMM.parseLoadModule(xsink, xsink, name, pgm)) {
        assert(!xsink);
        return nullptr;
    }

    return loadModuleError(name, xsink);
}

//! Parses a module specification of the form "<feature>[<op> <version>]"
/** @param spec the specification as given in the source
    @param name the feature name is returned here
    @param op the version operator is returned here, or MOD_OP_NONE if no version constraint was given
    @param version the version is returned here; only valid if \a op is not MOD_OP_NONE
    @param xsink exception sink

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_parse_module_spec(const char* spec, QoreString& name, mod_op_e& op, version_list_t& version,
        ExceptionSink& xsink) {
    op = MOD_OP_NONE;

    char* p = strchrs(spec, "<>=");
    if (!p) {
        name = spec;
        name.trim();
        return 0;
    }

    name.set(spec, p - spec);
    name.trim();

    QoreString ops;
    do {
        if (!qore_isblank(*p)) {
            ops.concat(*p);
        }
        ++p;
    } while (*p == '<' || *p == '>' || *p == '=' || qore_isblank(*p));

    // get version operator
    if (!ops.compare("<")) {
        op = MOD_OP_LT;
    } else if (!ops.compare("<=")) {
        op = MOD_OP_LE;
    } else if (!ops.compare("=") || !ops.compare("==")) {
        op = MOD_OP_EQ;
    } else if (!ops.compare(">=")) {
        op = MOD_OP_GE;
    } else if (!ops.compare(">")) {
        op = MOD_OP_GT;
    } else {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(spec), "module '%s': cannot parse "
            "module operator '%s'; expecting one of: '<', '<=', '=', '>=', or '>'", spec, ops.c_str());
        return -1;
    }

    char ec = version.set(p);
    if (ec) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(spec), "module '%s': only numeric "
            "digits and '.' characters are allowed in module/feature version specifications, got '%c'", spec, ec);
        return -1;
    }

    if (!version.size()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(spec), "module '%s': empty version "
            "specification given in feature/module request", spec);
        return -1;
    }

    return 0;
}

void qore_check_aot_module_version(const char* spec, ExceptionSink& xsink) {
    QoreString name;
    mod_op_e op;
    version_list_t version;
    if (qore_parse_module_spec(spec, name, op, version, xsink)) {
        return;
    }
    if (op == MOD_OP_NONE) {
        xsink.raiseException("LOAD-MODULE-ERROR", "missing version in compiled requirement '%s'", spec);
    } else if (QoreAbstractModule* mi = QMM.findModule(name.c_str())) {
        check_module_version(mi, op, version, xsink);
    } else if (!strcmp(name.c_str(), "qore") || qoreFeatureList.find(name.c_str()) != qoreFeatureList.end()) {
        check_qore_version(name.c_str(), op, version, xsink);
    } else {
        xsink.raiseException("LOAD-MODULE-ERROR", "compiled requirement '%s' has no loaded module", spec);
    }
}

bool QoreModuleManager::findAvailableOptionalModule(ExceptionSink& xsink, const std::vector<std::string>& specs,
        QoreProgram* path_pgm, std::string& available) {
    for (size_t i = 0; i < specs.size(); ++i) {
        // a module that is not checked is not one that is unavailable: the check ends with an error (qore#9787)
        if (i && !(i % 10) && qore_check_cancel(&xsink, "AOT optional module check")) {
            return false;
        }
        ExceptionSink tmp;
        QoreModuleLoadSinkGuard tmp_guard(tmp);
        QoreString name;
        mod_op_e op;
        version_list_t version;
        if (qore_parse_module_spec(specs[i].c_str(), name, op, version, tmp)) {
            QoreModuleLoadDroppedExceptions::drop(tmp);
            continue;
        }
        const unsigned found_count = qore_get_cancel_found_count();
        loadModuleIntern(tmp, tmp, name.c_str(), nullptr, false, op, op == MOD_OP_NONE ? nullptr : &version,
            nullptr, nullptr, QMLO_NONE, 0, nullptr, path_pgm);
        if (!tmp) {
            available = specs[i];
            return true;
        }
        // an error that depends on the stack of the thread does not tell whether the module is available: taken
        // as unavailable, it would make the module load with its branch for the optional module being unavailable
        // in this thread and be found stale in a larger one; the load fails instead, as the load of a source module
        // that runs short of the stack does (issue #6047)
        // so is a load that did not run to its end: the module may be available (qore#9787)
        if (qore_has_thread_stack_error(tmp) || qore_get_cancel_found_count() != found_count) {
            xsink.assimilate(tmp);
            return false;
        }
        QoreModuleLoadDroppedExceptions::drop(tmp);
    }
    return false;
}

bool QoreModuleManager::checkAvailableOptionalModule(ExceptionSink& xsink, const std::vector<std::string>& specs,
        std::string& available) {
    QoreModuleLoadDroppedExceptions dropped;
    // the locks of a module load, in its order (see runTimeLoadModule())
    QoreModuleLoadLockHelper aot_init_al;
    OptLocker ol(&mutex);
    return findAvailableOptionalModule(xsink, specs, nullptr, available);
}

//! The checks of the loader for the optional modules of a module of a build tree (see qore_aot_check_module_sources())
/** @param info the module's metadata record
    @param deps the files of the module's dependency file
*/
static QoreAOTModuleCheck qore_aot_check_module_optional_modules(const QoreAOTModuleFileInfo& info,
        const std::set<std::string>& deps, std::string& reason, std::string& dependency, std::string& error) {
    if (info.unavailable_optional_modules.empty()) {
        return QoreAOTModuleCheck::CURRENT;
    }

    // the dependencies are found as the loader finds them for the module: with its own module path directories
    // around those of the process (see loadBinaryModuleFromPath())
    std::unique_ptr<QoreModulePathScope> path_scope;
    if (!info.prepended_module_paths.empty() || !info.appended_module_paths.empty()) {
        path_scope = std::make_unique<QoreModulePathScope>(nullptr, info.prepended_module_paths,
            info.appended_module_paths);
    }

    // a candidate file of a module that the compile did not see (the dependency file lists those it saw, whose
    // contents the caller has compared): the module may be available now
    for (const std::string& spec : info.unavailable_optional_modules) {
        size_t end = spec.find_first_of(" \t<>=!");
        std::string name = spec.substr(0, end);
        if (name.empty()) {
            continue;
        }
        std::vector<std::string> files;
        QMM.getModuleCandidateFiles(name.c_str(), nullptr, files);
        for (const std::string& file : files) {
            if (deps.find(file) == deps.end()) {
                reason = "a file of optional module '" + spec + "' was not there when it was compiled";
                dependency = file;
                return QoreAOTModuleCheck::STALE;
            }
        }
    }

    // the module loader's own check: a module that can be loaded now
    ExceptionSink xsink;
    std::string available;
    if (QMM.checkAvailableOptionalModule(xsink, info.unavailable_optional_modules, available)) {
        reason = "optional module '" + available + "' was not available when it was compiled, but it is available "
            "now";
        return QoreAOTModuleCheck::STALE;
    }
    if (xsink) {
        error = "its optional modules cannot be checked in this thread";
        xsink.clear();
        return QoreAOTModuleCheck::ERROR;
    }
    return QoreAOTModuleCheck::CURRENT;
}

QoreAOTModuleCheck qore_aot_check_module_sources(const char* qmod, std::string& reason, std::string& dependency,
        std::string& error) {
#ifdef _Q_WINDOWS
    // a module of a build tree is not checked on Windows (see qore_build_aot_module_is_stale())
    return QoreAOTModuleCheck::CURRENT;
#else
    struct stat sb;
    if (stat(qmod, &sb) || !S_ISREG(sb.st_mode)) {
        error = "it is not a regular file";
        return QoreAOTModuleCheck::ERROR;
    }
    const int64 qmod_mtime = qore_module_stat_mtime_ns(sb);

    // a module compiled against other builtin API metadata than that of this libqore, which the loader loads the
    // source of instead (see loadBinaryModuleFromPath(), qore#7183)
    QoreAOTModuleFileInfo info;
    std::string info_error;
    QoreAOTModuleInfoStatus info_status = qoreAOTReadModuleInfo(qmod, info, info_error);
    if (info_status == QoreAOTModuleInfoStatus::INVALID) {
        // the loader refuses a module whose record it cannot read, such as one of another record version (written by
        // another qcc), and loads its source instead: the module is compiled again
        reason = "its module metadata cannot be read: " + info_error;
        dependency = qmod;
        return QoreAOTModuleCheck::STALE;
    }
    if (info_status == QoreAOTModuleInfoStatus::FOUND && info.builtin_api_identity != qore_builtin_api_identity) {
        reason = "it was compiled against other builtin API metadata (builtin API identity '"
            + info.builtin_api_identity + "') than the Qore library has ('" + qore_builtin_api_identity + "')";
        dependency = qmod;
        return QoreAOTModuleCheck::STALE;
    }

    std::string depfile = std::string(qmod) + ".d";
    std::map<std::string, QoreAOTModuleSourceFingerprint> fingerprints;
    std::string fingerprint_file = depfile + QORE_AOT_MODULE_FINGERPRINT_SUFFIX;
    if (!qore_aot_read_module_source_fingerprints(fingerprint_file, fingerprints)) {
        error = "cannot read its source fingerprints";
        dependency = fingerprint_file;
        return QoreAOTModuleCheck::ERROR;
    }
    std::vector<std::string> deps;
    struct stat dsb;
    if (stat(depfile.c_str(), &dsb) && errno == ENOENT) {
        // Ninja reads the dependency file of a rule into its log and removes it: the fingerprints, which qcc writes
        // with it, list the same files (but one that qcc could not read)
        for (const auto& i : fingerprints) {
            deps.push_back(i.first);
        }
    } else {
        std::string depfile_target;
        if (!qore_read_module_depfile(depfile, depfile_target, deps)) {
            error = "cannot read its dependency file";
            dependency = depfile;
            return QoreAOTModuleCheck::ERROR;
        }
        if (!qore_module_depfile_names_module(depfile, depfile_target, qmod)) {
            error = "its dependency file describes another module ('" + depfile_target + "')";
            dependency = depfile;
            return QoreAOTModuleCheck::ERROR;
        }
    }

    // the comparison of the loader (qore_module_source_changed()), except that a file that cannot be read fails
    ExceptionSink xsink;
    for (size_t i = 0; i < deps.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(&xsink, "AOT module source check")) {
            error = "cancelled";
            return QoreAOTModuleCheck::ERROR;
        }
        const std::string& dep = deps[i];
        QoreAOTSourceStatFingerprint st;
        if (!getAOTSourceStatFingerprint(dep.c_str(), st)) {
            reason = "a dependency no longer exists";
            dependency = dep;
            return QoreAOTModuleCheck::STALE;
        }
        auto fi = fingerprints.find(dep);
        if (fi == fingerprints.end()) {
            // as without a fingerprint: a newer file has changed
            if (static_cast<int64>(st.mtime_ns) > qmod_mtime) {
                reason = "a dependency is newer than the module";
                dependency = dep;
                return QoreAOTModuleCheck::STALE;
            }
            continue;
        }
        if (st.size == fi->second.size && st.mtime_ns == fi->second.mtime_ns) {
            continue;
        }
        if (st.size != fi->second.size) {
            reason = "a dependency has changed since it was compiled";
            dependency = dep;
            return QoreAOTModuleCheck::STALE;
        }
        uint64_t hash;
        if (!qore_module_source_hash(dep, st, hash, xsink)) {
            xsink.clear();
            error = "cannot read a dependency";
            dependency = dep;
            return QoreAOTModuleCheck::ERROR;
        }
        if (hash != fi->second.hash) {
            reason = "a dependency has changed since it was compiled";
            dependency = dep;
            return QoreAOTModuleCheck::STALE;
        }
    }

    // a module with failed %try-module directives (qcc lists the paths where their modules are not)
    struct stat osb;
    std::string optional = depfile + ".optional";
    if (stat(optional.c_str(), &osb) || !osb.st_size) {
        return QoreAOTModuleCheck::CURRENT;
    }
    // a module without metadata records no failed %try-module directive
    if (info_status == QoreAOTModuleInfoStatus::NONE) {
        return QoreAOTModuleCheck::CURRENT;
    }
    std::set<std::string> dep_set(deps.begin(), deps.end());
    return qore_aot_check_module_optional_modules(info, dep_set, reason, dependency, error);
#endif
}

void QoreModuleManager::getModuleCandidateFiles(const char* name, QoreProgram* pgm,
        std::vector<std::string>& files) {
    getModuleCandidatePaths(name, pgm, files, false);
}

void QoreModuleManager::getMissingModuleCandidateFiles(const char* name, QoreProgram* pgm,
        std::vector<std::string>& files) {
    getModuleCandidatePaths(name, pgm, files, true);
}

void QoreModuleManager::getModuleCandidatePaths(const char* name, QoreProgram* pgm,
        std::vector<std::string>& files, bool missing) {
    std::vector<std::string> dirs;
    {
        AutoLocker al(mutex);
        std::vector<std::string> prepended, appended;
        qore_program_private::getEffectiveModulePathLists(pgm, prepended, appended);
        dirs.insert(dirs.end(), prepended.begin(), prepended.end());
        for (const std::string& dir : moduleDirList) {
            dirs.push_back(dir);
        }
        dirs.insert(dirs.end(), appended.begin(), appended.end());
    }

    // the working directory, for the paths of the missing files: the build checks them from another directory than
    // the one qcc runs in
    std::string cwd;
    if (missing) {
        std::unique_ptr<char, decltype(&free)> dir(getcwd(nullptr, 0), &free);
        if (dir) {
            cwd = dir.get();
        }
    }
    auto add = [&files, missing, &cwd](const QoreString& path) {
        struct stat sb;
        // the module that the loader uses for a link into another build of the source tree (qore#7030)
        QoreString used(path);
        QoreString found_link;
        bool found = qore_find_build_qmod(used, found_link, sb) && S_ISREG(sb.st_mode);
        if (missing) {
            if (!found) {
                // an absolute path
                if (path.c_str()[0] == '/' || cwd.empty()) {
                    files.emplace_back(path.c_str());
                } else {
                    files.emplace_back(cwd + "/" + path.c_str());
                }
            }
            return;
        }
        if (found) {
            char* resolved = realpath(used.c_str(), nullptr);
            files.emplace_back(resolved ? resolved : used.c_str());
            free(resolved);
        }
    };
    // every directory is searched: a list that ended early would leave files out of the dependencies of a build and
    // out of the check of an optional module (qore#9787); the time is proportional to the number of directories
    for (size_t i = 0; i < dirs.size(); ++i) {
        // the flat and split module forms
        for (const char* sub : {"", name}) {
            QoreString base(dirs[i]);
            if (*sub) {
                base.sprintf(QORE_DIR_SEP_STR "%s", sub);
            }
            for (unsigned ai = 0; ai < qore_mod_api_list_len; ++ai) {
                QoreString path(base);
                path.sprintf(QORE_DIR_SEP_STR "%s-api-%d.%d.qmod", name, qore_mod_api_list[ai].major,
                    qore_mod_api_list[ai].minor);
                add(path);
            }
            QoreString path(base);
            path.sprintf(QORE_DIR_SEP_STR "%s.qmod", name);
            add(path);
            path = base;
            path.sprintf(QORE_DIR_SEP_STR "%s.qm", name);
            add(path);
        }
    }
}

int QoreModuleManager::parseLoadModule(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
        QoreProgram* pgm, bool reexport, const QoreProgramLocation* loc, bool requires_directive) {
    //printd(5, "ModuleManager::parseLoadModule(name: %s, pgm: %p, reexport: %d)\n", name, pgm, reexport);

    assert(!xsink);

    // a module that is loaded from its source is parsed in the stack of the parse that requires it, and the parses
    // nest with the modules that require each other, with the parser's large frames and no stack check of their own:
    // loadModuleIntern() stops the load while enough stack remains (qore_module_load_check_stack(); not for a module
    // that the Program already has, which loads nothing), and its error is a parse error of the directive below
    // (issue #6047)

    QoreString str;
    mod_op_e mo;
    version_list_t iv;
    if (qore_parse_module_spec(name, str, mo, iv, xsink)) {
        return -1;
    }

    QoreAbstractModule* mod = nullptr;
    // the last module registration before the load: the module is loaded by this request if it is registered after
    // it (qore#6351)
    uint64_t reg_seq_before = getModuleRegistrationSeq();
    {
        // released after the mutex below
        QoreModuleLoadDroppedExceptions dropped;
        // the warnings of the module loader for this load are reported by the parse action of pgm (see
        // qore_report_module_load_warning())
        QoreModuleLoadWarningFrameHelper mlwfh(pgm, loc);
        // a directive (a request with a location) is the code of pgm; any other request is not (qore#7908)
        QoreDirectiveLoadHelper dlh(loc ? pgm : nullptr);
        OptLocker ol(&mutex);
        // Load module; handle reexport flag separately to ensure correct module context
        try {
            mod = loadModuleIntern(xsink, wsink, str.c_str(), pgm, false, mo, mo == MOD_OP_NONE ? nullptr : &iv);
        } catch (const std::bad_alloc&) {
            // an error of the load, which is handled below: a C++ exception would leave the parser of the source with
            // the directive, which does not release the values on its stack then (qore#9202)
            mod = nullptr;
            qore_raise_allocation_failure(&xsink, "the load of a module");
        }
        if (mod && !xsink) {
            // a directive parsed into the Program of the module that this thread is loading is a direct requirement
            // of that module (#7796); not one of another Program that the module's code parses while it is loaded,
            // nor one of a module that does not have its own Program (the module context of a binary module is
            // set only after its initialization)
            QoreAbstractModule* reqmi = get_reexport_module();
            if (reqmi && reqmi != mod && reqmi->getModuleProgram() == pgm) {
                reqmi->addModuleRequirement(mod->getName());
                if (requires_directive) {
                    reqmi->mandatory_reqmod.insert(mod->getName());
                }
            }
            // If reexport directive is present, register module for reexport (module context is correct here)
            if (reexport) {
                ModuleReExportHelper mrh(mod, true);
            }
        }
    }

    // Keep every constraint separately from the deduplicated provider/import lists. A failed
    // %try-module took its fallback branch and imposes no runtime requirement.
    if (loc && !xsink && mo != MOD_OP_NONE) {
        qore_program_private::get(*pgm)->parse_module_versions.emplace_back(
            mod ? mod->getName() : str.c_str(), std::string(get_op_string(mo)) + " " + *iv);
    }
    if (mod) {
        assert(!xsink);
        qore_program_private* pp = qore_program_private::get(*pgm);
        pp->addParseModule(mod->getName());
        // the options that a directive gave the module, which an AOT module compiled from this Program gives its
        // dependency when it loads it (qore#6406): the options a module loaded by the Program inherits from it (see
        // loadSeparatedModule()), without those that relieve restrictions
        if (loc) {
            pp->addParseModuleRestrictions(mod->getName(), get_inherited_module_parse_options(pgm->getParseOptions(),
                PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS | PO_ENABLE_DEBUG) & ~QoreParseOptions::POSITIVE_OPTIONS);
        }
        // a request before or after the header of the module parsed (qore#6351)
        pp->addModuleRequest(str.c_str(), mod->getName(), mod->getRegistrationSeq() > reg_seq_before);
        // a module that a directive of the parse loaded, in parse order: an AOT module or program compiled from the
        // Program imports it (qore#8195)
        if (loc) {
            // a request by a relative path names the file that the module loader resolves against the script dir of
            // the parse (see loadModuleIntern()), which an executable embeds unless a module dir has it
            std::string rel_path;
            const char* spec = str.c_str();
            if (spec[0] == '.' && (spec[1] == '/' || spec[1] == '.')) {
                QoreString path(str);
                q_normalize_path(path, qore_program_ops(pgm).parseGetScriptDir());
                rel_path = path.c_str();
            }
            pp->addParseModuleImport(spec, mod->getName(), std::move(rel_path), reexport);
            // the dependencies of an AOT module compiled from the Program are its %requires directives that the
            // parse read (qore#9303)
            if (requires_directive) {
                pp->addParseRequiresDirective(spec, loc->getFile(), reexport);
            }
        }
    } else if (loc && !xsink && strcmp(str.c_str(), "qore")
            && qoreFeatureList.find(str.c_str()) != qoreFeatureList.end()) {
        // a builtin feature that the Program has (ex: "debug"), which a compiled program requires as well (qore#8195)
        qore_program_private* pp = qore_program_private::get(*pgm);
        pp->addParseModuleImport(str.c_str(), str.c_str(), std::string(), reexport);
        if (requires_directive) {
            pp->addParseRequiresDirective(str.c_str(), loc->getFile(), reexport);
        }
    }

    if (loc && xsink && qore_has_thread_stack_error(xsink)) {
        // the module, or a module that it loads, could not be parsed or initialized within the stack of this thread
        // or with the memory that is left (see qore_has_thread_stack_error()): this is not a module that is not
        // available, so the error is a parse error of the parse that loads it, which the parse directive does not
        // handle as the error of its load (as for %try-module, whose module would be replaced by its fallback code
        // depending on the thread's stack or the memory)
        qore_program_private::get(*pgm)->collectModuleLoadErrors(*loc, xsink);
        // the exceptions keep the locations where the parse ran short of stack
        qore_program_private::addParseException(pgm, xsink);
        return -1;
    }

    return xsink ? -1 : 0;
}

// the innermost object of the current thread
static constinit thread_local QoreModuleLoadDroppedExceptions* module_load_dropped_exceptions = nullptr;

QoreModuleLoadDroppedExceptions::QoreModuleLoadDroppedExceptions() noexcept : prev(module_load_dropped_exceptions) {
    module_load_dropped_exceptions = this;
}

QoreModuleLoadDroppedExceptions::~QoreModuleLoadDroppedExceptions() {
    assert(module_load_dropped_exceptions == this);
    // the code that runs below makes module loads of its own
    module_load_dropped_exceptions = prev;
    for (Dropped& d : dropped) {
        if (d.report) {
            // reports the exceptions and releases them
            d.xsink.handleExceptions();
            continue;
        }
        QoreException* e = qore_exception_sink_ops(&d.xsink).catchException();
        assert(e);
        qore_es_private::releaseExceptions(e, *work);
    }
}

void QoreModuleLoadDroppedExceptions::drop(ExceptionSink& xsink, bool report) {
    bool plain = true;
    for (const QoreException* e = qore_es_private::get(xsink)->head; e; e = e->next) {
        if (!is_plain_exception_value(e->err) || !is_plain_exception_value(e->desc)
                || !is_plain_exception_value(e->arg)) {
            plain = false;
            break;
        }
    }
    QoreModuleLoadDroppedExceptions* top = module_load_dropped_exceptions;
    // every caller that locks the mutex for a load has one
    assert(plain || top);
    if (plain || !top) {
        if (report) {
            xsink.handleExceptions();
        } else {
            xsink.clear();
        }
        return;
    }
    if (!top->work) {
        top->work.emplace();
    }
    top->dropped.emplace_back(report);
    // the exceptions are not counted as active in the thread while the rest of the load runs
    ExceptionSink& held = top->dropped.back().xsink;
    held.markExternallyManaged();
    held.assimilate(xsink);
    // a thread exit is dropped with the sink, as by ExceptionSink::clear()
    qore_es_private::get(held)->thread_exit = false;
}

QoreModuleLoadSinkGuard::~QoreModuleLoadSinkGuard() {
    if (!xsink.isException()) {
        return;
    }
    try {
        QoreModuleLoadDroppedExceptions::drop(xsink, true);
    } catch (const std::bad_alloc&) {
        // left in the sink, which reports and releases them when it is destroyed
    }
}

ChildAttachHelper::ChildAttachHelper(QoreAbstractModule& mi, const std::string& name) : mi(mi), name(name) {
    assert(!mi.children_attaching);
    mi.children_attaching = true;
    mi.children_attaching_tid = q_gettid();
    child_attach_set.insert(name);
}

ChildAttachHelper::~ChildAttachHelper() {
    mi.children_attaching = false;
    mi.children_attaching_tid = 0;
    child_attach_set.erase(name);
    // wake any thread waiting for this module's children to be attached; their waits end first, before they run
    // again (qore#8919, see endModuleLoadWaits())
    if (QMM.module_load_waiting) {
        qore_wait_graph_end_thread_waits(&mi);
        QMM.module_load_cond.broadcast();
    }
}

//! Reports a child module declaration that could not be honored
/** A child declared with %try-child-module is optional, so neither a skipped nor a failed child is an
    error for the parent; the diagnostic is reported as a warning instead.

    A broken child is reported unconditionally, as \c MODULE-CHILD-FAILED: if no caller can receive the
    warning (see qore_report_module_load_warning()), as when warnings are disabled, the message is written to
    \c stderr.  A broken extension must never be silently indistinguishable from an absent one.  For a module
    loaded by \c %%requires, which has no warning sink separate from its exception sink (raising the warning
    there would make it a parse error), the warning is a parse warning of the code with the directive.

    A skipped child (\c MODULE-CHILD-SKIPPED) reflects a deliberate restriction (the child is blacklisted, or the
    container Program cannot load modules) and is only reported when warnings are enabled.
*/
static void qore_report_child_module_not_attached(ExceptionSink& xsink, ExceptionSink& wsink,
        int warning_mask, const char* mod_name, const ChildModuleInfo& c) {
    const bool failed = c.status == CMS_FAILED;
    if (!warning_mask && !failed) {
        return;
    }

    SimpleRefHolder<QoreStringNode> warn_desc(failed
        ? new QoreStringNodeMaker("module '%s': child module '%s' declared with %%try-child-module is "
            "present but failed to load and was skipped; the module was loaded without it: %s: %s",
            mod_name, c.name.c_str(), c.err.c_str(), c.desc.c_str())
        : new QoreStringNodeMaker("module '%s': child module '%s' declared with %%try-child-module was "
            "not attached: %s", mod_name, c.name.c_str(), c.desc.c_str()));

    // reported where the other warnings of the module loader go (see qore_report_module_load_warning()); the
    // warning's argument is the name of the child module
    qore_report_module_load_warning(xsink, &xsink == &wsink ? nullptr : &wsink, warning_mask, failed,
        failed ? "MODULE-CHILD-FAILED" : "MODULE-CHILD-SKIPPED", c.name.c_str(), warn_desc.release());
}

bool QoreModuleManager::hasUserModuleDependencyPath(const std::string& from, const std::string& to) {
    strset_t seen;
    std::vector<std::string> stack;
    stack.push_back(from);
    while (!stack.empty()) {
        const std::string cur = stack.back();
        stack.pop_back();
        if (!seen.insert(cur).second) {
            continue;
        }
        const strset_t* deps = md_map.getDeps(cur);
        if (!deps) {
            continue;
        }
        if (deps->find(to) != deps->end()) {
            return true;
        }
        for (const std::string& d : *deps) {
            stack.push_back(d);
        }
    }
    return false;
}

int QoreModuleManager::attachChildModules(QoreAbstractModule& mi, ExceptionSink& xsink, ExceptionSink& wsink,
        int warning_mask) {
    if (!mi.hasChildModules()) {
        return 0;
    }

    const std::string mname = mi.getName();

    while (true) {
        if (mi.children_done) {
            return 0;
        }

        // ignore re-entrant attaches in this thread; this happens when two modules declare each other as
        // children, and when a child module requires its own parent
        if (child_attach_set.find(mname) != child_attach_set.end()) {
            return 0;
        }

        if (!mi.children_attaching) {
            break;
        }

        // another thread is attaching this module's children; wait for it to finish so that this load does
        // not return before the children have been registered.  The thread attaching them can wait, while it
        // attaches them, for this thread: for the build of a lazy shared value that this thread runs, or for a
        // module that this thread loads; the wait is checked in the wait-for graph like a wait for a module load
        // (qore#8919)
        if (checkModuleLoadCycle(mname.c_str(), mi.children_attaching_tid, &mi, xsink)) {
            return -1;
        }
        ++module_load_waiting;
        int wait_rc = module_load_cond.waitWithInterrupt(mutex, &xsink);
        --module_load_waiting;
        clearModuleLoadWaitEdge(q_gettid());
        if (wait_rc == QORE_COND_RESULT_INTERRUPTED) {
            return -1;
        }
    }

    ChildAttachHelper cah(mi, mname);

    // the children of a library module are attached as library code: a module that a tenant chose is not one of
    // them, and a child that is not library code is governed by the sandbox of the code that loaded the parent
    QoreModuleInitSandboxBarrierHelper library_attach(mi.isTrusted());

    // parse options and module search paths for child loads come from the parent module's Program, so that
    // child resolution does not depend on which Program triggered the parent's load; AOT-compiled user
    // modules are loaded as binary modules but have a module Program registered with the AOT runtime
    QoreProgram* ppgm = mi.isUser()
        ? static_cast<QoreUserModule&>(mi).getProgram()
        : qore_aot_get_module_pgm(mi.getName());
    const bool no_modules = ppgm && (ppgm->getParseOptions() & PO_NO_MODULES);

    bool all_done = true;
    for (ChildModuleInfo& c : mi.children) {
        // CMS_FAILED is final for the life of the process: a module load failure is deterministic, so
        // retrying the child's failing parse on every load of the parent would only repeat the cost and the
        // diagnostic.  The recorded failure stays visible in the module hash
        if (c.status == CMS_ATTACHED || c.status == CMS_ABSENT || c.status == CMS_FAILED) {
            continue;
        }

        // a blacklisted child is excluded on purpose, whether or not it is installed: it is skipped, not loaded,
        // and as a module cannot be removed from the blacklist, the skip is final and reported once
        {
            bl_map_t::const_iterator bi = mod_blacklist.find(c.name);
            if (bi != mod_blacklist.end()) {
                QoreStringMaker reason("module '%s' was blacklisted %s", c.name.c_str(), bi->second.c_str());
                if (c.status != CMS_SKIPPED || c.desc != reason.c_str()) {
                    c.status = CMS_SKIPPED;
                    c.desc = reason.c_str();
                    c.desc_restricted_safe = true;
                    qore_report_child_module_not_attached(xsink, wsink, warning_mask, mi.getName(), c);
                }
                continue;
            }
        }

        if (no_modules) {
            // module loading is not allowed in the parent module's Program; degrade predictably and retry
            // the attach if the module is loaded again in a context where modules are allowed
            c.status = CMS_SKIPPED;
            c.desc = "module loading is not allowed in the parent module's Program object (PO_NO_MODULES)";
            c.desc_restricted_safe = true;
            all_done = false;
            qore_report_child_module_not_attached(xsink, wsink, warning_mask, mi.getName(), c);
            continue;
        }

        ExceptionSink cx;
        QoreModuleLoadSinkGuard cx_guard(cx);
        QoreString cname;
        mod_op_e op = MOD_OP_NONE;
        version_list_t version;
        bool not_found = false;
        QoreAbstractModule* cmi = nullptr;
        if (!qore_parse_module_spec(c.spec.c_str(), cname, op, version, cx)) {
            printd(5, "QoreModuleManager::attachChildModules() '%s': attaching child '%s'\n", mi.getName(),
                cname.c_str());
            // the child's warnings are its own: with no warning sink of the caller's separate from its exception
            // sink (the %requires path), they are reported as for a module loaded with %requires (see
            // qore_report_module_load_warning()), and not raised in the caller's sink, where they would fail the
            // import of the module that declares the child
            cmi = loadModuleIntern(cx, &xsink == &wsink ? cx : wsink, cname.c_str(), nullptr, false, op,
                op == MOD_OP_NONE ? nullptr : &version, nullptr, nullptr, QMLO_NONE, warning_mask, nullptr,
                ppgm, &not_found);
        }

        if (!cx && cmi && qore_is_aot_user_module(cmi->getName())) {
            // Source child modules execute their init closure during global registration.  AOT module
            // initialization is deferred until the module is applied to a Program, but child attachment
            // intentionally loads with pgm=nullptr so the optional child cannot change the parent's public
            // namespace.  Run the AOT child initializer against its private module Program to preserve both
            // contracts: the extension side effects are active, and no child symbols are reexported.
            AutoUnlocker au(&mutex);
            qore_aot_initialize_module(cmi->getName(), cx);
        }

        if (!cx) {
            // a null module with no exception means that the child's load is already in progress in this
            // thread (i.e. the child was loaded explicitly and pulled its parent in); it will complete
            // normally, so it is attached in either case
            c.status = CMS_ATTACHED;
            // ensure that the parent is only deleted after the child, which holds references to the parent's
            // classes; binary modules are not deleted by delUser() and must not be tracked here
            if (cmi && cmi->isUser() && mi.isUser()) {
                // do not record the edge if the parent must already be deleted before the child: that
                // happens when modules declare each other as children, and a cycle in the dependency map
                // would make module teardown impossible.  The existing edge, which comes from a %requires,
                // reflects a real symbol dependency and is the one to keep
                if (hasUserModuleDependencyPath(cmi->getName(), mi.getName())) {
                    printd(5, "QoreModuleManager::attachChildModules() '%s': not adding a dependency on child "
                        "'%s'; the child already depends on this module\n", mi.getName(), cmi->getName());
                } else {
                    setUserModuleDependency(mi.getName(), cmi->getName());
                }
            }
            continue;
        }

        if (not_found) {
            // the child is not installed: this is not an error
            c.status = CMS_ABSENT;
            QoreModuleLoadDroppedExceptions::drop(cx);
            continue;
        }

        if (qore_has_thread_stack_error(cx)) {
            // the child could not be parsed or initialized within the stack of this thread, which says nothing about
            // the child:
            // the extensions of a module must not depend on the thread that loads it, so the child stays pending,
            // to be attached by a load of the module in a thread with a larger stack, and the load fails
            xsink.assimilate(cx);
            return -1;
        }

        // The child is present but could not be loaded.  The declaration is optional, so this does not fail
        // the parent: an extension that cannot be used must never make the module that declares it
        // unusable.  Record the child's own error for introspection, report it, and carry on with the next
        // declaration
        c.status = CMS_FAILED;
        QoreStringValueHelper err(cx.getExceptionErr());
        QoreStringValueHelper desc(cx.getExceptionDesc());
        c.err = err->empty() ? "LOAD-MODULE-ERROR" : err->c_str();
        c.desc = desc->c_str();
        // the description was built for the code that requested the load (qore#7507)
        c.desc_restricted_safe = qore_msg_restricted();
        QoreModuleLoadDroppedExceptions::drop(cx);

        qore_report_child_module_not_attached(xsink, wsink, warning_mask, mi.getName(), c);
    }

    if (all_done) {
        mi.children_done = true;
    }

    return 0;
}

int QoreModuleManager::queueChildModules(QoreAbstractModule& mi, ExceptionSink& xsink, ExceptionSink& wsink,
        int warning_mask) {
    if (mi.hasChildModules() && !mi.children_done) {
        bool found = false;
        for (const std::string& i : child_attach_queue) {
            if (i == mi.getName()) {
                found = true;
                break;
            }
        }
        if (!found) {
            child_attach_queue.push_back(mi.getName());
        }
    }

    // Child modules are attached at the outermost module load boundary in this thread: a child parsed while
    // an enclosing module load is still in progress cannot resolve that module's symbols, since the loader
    // returns silently for a feature already reserved by this thread.  See
    // design/qore-module-structure.md "Child Modules"
    if (module_load_depth > 0 || child_attach_queue.empty()) {
        return 0;
    }

    // if the enclosing load already failed, record child statuses without adding to the caller's sink; a
    // broken child never fails the parent in any case, so only an interrupted attach can be lost here, and
    // that is reported by the enclosing failure
    const bool use_scratch = (bool)xsink;
    ExceptionSink scratch;
    QoreModuleLoadSinkGuard scratch_guard(scratch);
    // ensure that the scratch sink is empty on every exit path; a discarded sink would otherwise report the
    // exception on the console when it is destroyed
    ON_BLOCK_EXIT([&scratch]() { QoreModuleLoadDroppedExceptions::drop(scratch); });
    ExceptionSink& sink = use_scratch ? scratch : xsink;

    int rc = 0;
    while (!child_attach_queue.empty()) {
        const std::string name = child_attach_queue.front();
        child_attach_queue.erase(child_attach_queue.begin());

        QoreAbstractModule* pmi = findModuleUnlocked(name.c_str());
        if (!pmi) {
            continue;
        }

        if (attachChildModules(*pmi, sink, wsink, warning_mask)) {
            // the attach was interrupted; leave the rest of the queue in place, it is drained when the next
            // module load completes in this thread
            rc = use_scratch ? 0 : -1;
            break;
        }
    }

    return rc;
}

void QoreModuleManager::registerUserModuleFromSource(const char* name, const char* src, QoreProgram* pgm,
        ExceptionSink& xsink) {
    QoreModuleLoadDroppedExceptions dropped;
    OptLocker ol(&mutex);
    loadModuleIntern(xsink, xsink, name, pgm, false, MOD_OP_NONE, 0, src);
}

// const char* path, const char* feature, ReferenceHolder<QoreProgram>& pgm

static void get_module_load_fail_thread_modifiers(const QoreProgram* ctx_pgm,
        QoreParseOptions& dep_restrictions, int64& relief_dom, const QoreModuleParseOptionMask*& po_mask) {
    dep_restrictions = qore_module_dependency_restrictions;
    relief_dom = (ctx_pgm && ctx_pgm == aot_dependency_relief_pgm) ? aot_dependency_relief_dom : 0;
    po_mask = thread_load_po_mask;
}

namespace {
//! Sets the parse option mask of the masked module load in progress in this thread; nested loads add to it
class QoreLoadParseOptionMaskHelper {
public:
    QoreLoadParseOptionMaskHelper(const QoreModuleParseOptionMask& mask) : saved(thread_load_po_mask) {
        if (saved) {
            combined = *saved;
        }
        combined |= mask;
        thread_load_po_mask = &combined;
    }

    ~QoreLoadParseOptionMaskHelper() {
        thread_load_po_mask = saved;
    }

    QoreLoadParseOptionMaskHelper(const QoreLoadParseOptionMaskHelper&) = delete;
    QoreLoadParseOptionMaskHelper& operator=(const QoreLoadParseOptionMaskHelper&) = delete;

private:
    const QoreModuleParseOptionMask* saved;
    QoreModuleParseOptionMask combined;
};
}

QoreParseOptions QoreModuleParseOptionMask::maskable() {
    // every user module has USER_MOD_PO; the style options are set by the module's own directives
    return ~(QoreParseOptions::POSITIVE_OPTIONS | QoreParseOptions::FREE_OPTIONS
        | QoreParseOptions(PO_STYLE_OPTIONS | USER_MOD_PO));
}

int QoreModuleParseOptionMask::check(const QoreParseOptions& strip, const QoreParseOptions& add,
        ExceptionSink* xsink) {
    const QoreParseOptions bad = (strip | add) & ~maskable();
    if (bad) {
        xsink->raiseException("MODULE-PARSE-OPTION-MASK-ERROR", "a module parse option mask may only strip or add "
            "restrictions; options " QLLX ":" QLLX " are explicitly-allowed, language, style or module options",
            bad.getHi(), bad.getLo());
        return -1;
    }
    const QoreParseOptions both = strip & add;
    if (both) {
        xsink->raiseException("MODULE-PARSE-OPTION-MASK-ERROR", "a module parse option mask cannot both strip and "
            "add options " QLLX ":" QLLX, both.getHi(), both.getLo());
        return -1;
    }
    return 0;
}

int QoreModuleManager::setParseOptionMask(const QoreModuleParseOptionMask& mask, ExceptionSink* xsink) {
    if (QoreModuleParseOptionMask::check(mask.strip, mask.add, xsink)) {
        return -1;
    }
    {
        std::lock_guard<std::mutex> lck(po_mask_lock);
        po_mask = mask;
    }
    // Changing the global module parse option mask can make previously failed loads succeed (qore#8988 fu6 S1)
    qore_clear_module_load_fail_cache();
    return 0;
}

QoreModuleParseOptionMask QoreModuleManager::getParseOptionMask() const {
    std::lock_guard<std::mutex> lck(po_mask_lock);
    return po_mask;
}

QoreModuleParseOptionMask QoreModuleManager::getLoadParseOptionMask() const {
    QoreModuleParseOptionMask rv = getParseOptionMask();
    if (thread_load_po_mask) {
        rv |= *thread_load_po_mask;
    }
    return rv;
}

//! returns the feature name of a module given by name or by path
static std::string get_module_feature_name(const char* name) {
    if (!strchrs(name, "./\\")) {
        return name;
    }
    QoreString tmp(name);
    return get_feature_from_path(tmp);
}

int QoreModuleManager::runTimeLoadModuleMasked(ExceptionSink& xsink, ExceptionSink& wsink, const char* name,
        QoreProgram* pgm, const QoreModuleParseOptionMask& mask, int warning_mask) {
    if (QoreModuleParseOptionMask::check(mask.strip, mask.add, &xsink)) {
        return -1;
    }
    {
        QoreLoadParseOptionMaskHelper lpomh(mask);
        if (runTimeLoadModule(xsink, wsink, name, pgm, nullptr, QMLO_NONE, warning_mask)) {
            return -1;
        }
    }
    // a module that was loaded before gets the mask as well
    return addModuleParseOptionMask(get_module_feature_name(name).c_str(), mask, &xsink);
}

int QoreModuleManager::addModuleParseOptionMask(const char* name, const QoreModuleParseOptionMask& mask,
        ExceptionSink* xsink) {
    if (QoreModuleParseOptionMask::check(mask.strip, mask.add, xsink)) {
        return -1;
    }
    QoreAbstractModule* mi = findModule(name);
    if (!mi) {
        xsink->raiseException("MODULE-PARSE-OPTION-MASK-ERROR", "module '%s' is not loaded", name);
        return -1;
    }
    // the module's code runs with the parse options of its Program
    QoreProgram* mpgm = mi->getModuleProgram();
    // the mask can complete %modern (it can add parts of it, such as PO_STRONG_ENCAPSULATION), which cannot be in
    // effect with a compatibility option of the module that %modern does not allow (issue #5682); the mask is refused
    // before anything is changed
    // the options that are checked are the ones that are applied: the write lock is held from the read to the change,
    // so that no other change comes between them (issue #6078)
    std::unique_lock<std::recursive_mutex> wl;
    QoreParseOptions masked;
    if (mpgm && !mask.empty()) {
        wl = std::unique_lock<std::recursive_mutex>(qore_program_private::getParseOptionsWriteLock(*mpgm));
        // the module's own options, which the mask replaces (issue #6207)
        QoreParseOptions current = qore_program_private::getSharedParseOptions(*mpgm);
        masked = mask.apply(current);
        if (qore_program_private_base::isModern(masked)
                && (masked & qore_program_private_base::modernIncompatibleOptions())) {
            QoreStringNode* desc = new QoreStringNodeMaker("module '%s': the parse option mask cannot be applied: ",
                name);
            qore_program_private_base::describeModernSetConflict(current, masked & ~current,
                masked & qore_program_private_base::modernIncompatibleOptions(), "set", *desc);
            xsink->raiseException("MODULE-PARSE-OPTION-MASK-ERROR", desc);
            return -1;
        }
    }
    mi->addParseOptionMask(mask);
    if (mpgm && !mask.empty()) {
        qore_program_private::forceReplaceParseOptions(*mpgm, masked);
        qore_program_private::setAOTInheritedParseOptions(*mpgm,
            mask.apply(qore_program_private::getAOTInheritedParseOptions(*mpgm)));
    }
    return 0;
}

QoreAbstractModule* QoreModuleManager::setupUserModule(ExceptionSink& xsink, std::unique_ptr<QoreUserModule>& mi,
        QoreUserModuleDefContextHelper& qmd, unsigned load_opt, int warning_mask) {
    // see if a module with this name is already registered
    QoreAbstractModule* omi = findModuleUnlocked(mi->getName());
    if (omi) {
        qmd.setDuplicate();
    }

    printd(5, "QoreModuleManager::setupUserModule() '%s' omi: %p\n", mi->getName(), omi);

    if (xsink) {
        return nullptr;
    }

    const char* name = qmd.get("name");

    if (!name) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': no feature name "
            "present in module", qore_msg_path(mi->getFileName()).c_str());
        return nullptr;
    }

    //printd(5, "QoreModuleManager::setupUserModule() path: %s name: %s feature: %s\n", mi->getFileName(), name,
    //  mi->getName());

    if (strcmp(mi->getName(), name)) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': provides feature "
            "'%s', expecting feature '%s', skipping, rename module to %s.qm to load",
            qore_msg_path(mi->getFileName()).c_str(), name,
            mi->getName(), name);
        return nullptr;
    }

    // see if a module with this name is already registered
    if (omi) {
        if (!(load_opt & QMLO_REINJECT)) {
            // if the module is the same, then do not return an error unless trying to inject
            if (mi->equalTo(omi)) {
                if (load_opt & QMLO_INJECT) {
                    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature "
                        "'%s' already loaded therefore cannot be used for injection unless the reinject flag is set",
                        qore_msg_path(mi->getFileName()).c_str(), name);
                    return nullptr;
                }
                return omi;
            }
            if (module_msg_hides_other_loads(mi->getProgram())) {
                xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s' is "
                    "already registered", qore_msg_path(mi->getFileName()).c_str(), name);
                return nullptr;
            }
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s' "
                "already registered by '%s'", qore_msg_path(mi->getFileName()).c_str(), name,
                qore_msg_path(omi->getFileName()).c_str());
            return nullptr;
        }
    }

    // get qore module description
    const char* desc = qmd.get("desc");
    if (!desc) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "description", qore_msg_path(mi->getFileName()).c_str(), name);
        return nullptr;
    }

    // get qore module version
    const char* version = qmd.get("version");
    if (!version) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "version", qore_msg_path(mi->getFileName()).c_str(), name);
        return nullptr;
    }

    // get qore module author
    const char* author = qmd.get("author");
    if (!author) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "author", qore_msg_path(mi->getFileName()).c_str(), name);
        return nullptr;
    }

    const char* url = qmd.get("url");

    const char* license = qmd.get("license");
    QoreString license_str(license ? license : "unknown");

    // record any child modules declared with %try-child-module; they are attached after the module has been
    // registered and published (see QoreModuleManager::attachChildModules())
    if (!qmd.child_vec.empty()) {
        mi->setChildModules(qmd.child_vec);
    }

    // the module serves the whole process, so the cancellation, the interrupts and the limits of the code that loads it
    // do not reach its initialization; they are raised in that code once the module is registered, as an exception
    // between the init closure and the registration would run the closure again (qore#10144)
    assert(module_load_frame);
    std::optional<QoreModuleInitCallerLimitsHelper> caller_limits;
    // issue #4254 do not run any initialization code while holding the global module lock
    if (qmd.hasInit()) {
        if (!module_load_frame->tenant_chosen && QoreModuleInitCallerLimitsHelper::prepare(xsink)) {
            return nullptr;
        }
        caller_limits.emplace(!module_load_frame->tenant_chosen);
        ModuleLoadMapHelper mlmh(name, xsink);

        // init & run module initialization code if any
        if (qmd.init(*mi->getProgram(), xsink)) {
            // The init closure may have registered data (factories, types) in foreign
            // modules (e.g., DataProvider) containing TAG_ENUM values that reference enum
            // declarations in this module's QoreProgram.  If we destroy the module now,
            // those enum declarations are freed and the TAG_ENUM values become dangling
            // pointers.  Keep the module alive (in the global list) so its QoreProgram
            // and enum declarations survive.  ImplicitModuleTransaction will clean up the
            // foreign registrations; the module's memory stays valid until process exit.
            mi->set(desc, version, author, url, license_str, qmd.takeDel());
            mi->setInitFailed(xsink);
            module_load_last_init_failed = true;
            qore_program_private::get(*mi->getProgram())->addUserFeature(mi->getName());
            if (omi) {
                // the module that a reinjection would have replaced stays in use under its name
                assert(load_opt & QMLO_REINJECT);
                addFailedReplacement(mi.release(), omi);
            } else {
                // a private module does not take the name of the module: other code can still load it
                if (mi->isPrivate()) {
                    renamePrivateModule(*mi);
                }
                omi = mi.release();
                addModule(omi);
                trySetUserModule(omi->getName());
            }
            // the module stays registered, so it keeps the records of its dependencies: the binary modules that it
            // requires are not deleted before it in delUser()
            qmd.setRegistered();
            return nullptr;
        }
        assert(!xsink);
        mi->setInitClosure(qmd.init_c.refSelf());
    }

    mi->set(desc, version, author, url, license_str, qmd.takeDel());

    // handle reinjections here
    if (omi) {
        assert(load_opt & QMLO_REINJECT);
        reinjectModule(omi);
        name = mi->getName();
        assert(umset.find(omi->getName()) == umset.end());
        mi->setLink(omi);
    } else if (mi->isPrivate()) {
        // rename to unique name
        renamePrivateModule(*mi);
        name = mi->getName();
    }

    //printd(5, "QoreModuleManager::setupUserModule() path: %s name: %s feature: %s injected: %d reinjected: %d "
    //  "orig: %s\n", mi->getFileName(), name, mi->getName(), mi->isInjected(), mi->isReInjected(),
    //  mi->getOrigName() ? mi->getOrigName() : "n/a");

    qore_program_private::get(*mi->getProgram())->addUserFeature(mi->getName());

    omi = mi.release();
    addModule(omi);
    trySetUserModule(name);
    // the module keeps the dependencies that its load registered
    qmd.setRegistered();

    return omi;
}

int QoreModuleManager::addModuleToBlacklist(const char* name, const char* msg) {
    AutoLocker al(mutex); // make sure checking and loading are atomic
    // see if a module with this name is already registered
    QoreAbstractModule* mi = findModuleUnlocked(name);
    if (mi) {
        return -1;
    }
    // a module whose load is in progress cannot be blacklisted either: every loader checks the blacklist before it
    // reserves the module's feature name in module_load_map with the mutex held, and then releases the mutex while
    // the module is parsed and initialized, so a module blacklisted then would still be loaded and registered.  A
    // terminal entry (loaded or failed) that is only kept for the threads waiting on it is not a load in progress:
    // a loaded module is found above, and a module that failed to load can be blacklisted
    {
        module_load_map_t::const_iterator li = module_load_map.find(name);
        if (li != module_load_map.end() && li->second.state == MLS_INITIALIZING) {
            return -1;
        }
    }

    // check if it's been blacklisted
    auto i = mod_blacklist.lower_bound(name);
    if ((i != mod_blacklist.end()) && i->first == name) {
        return -2;
    }

    // store std::string copies — callers pass TempEncodingHelper::c_str() buffers
    // that are freed once the helper destructs
    mod_blacklist.emplace_hint(i, std::string(name), std::string(msg));
    return 0;
}

int QoreModuleManager::checkBlacklist(ExceptionSink& xsink, const char* name) {
    // check if it's been blacklisted
    auto i = mod_blacklist.find(name);
    if (i != mod_blacklist.end()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s' was blacklisted %s",
            name, i->second.c_str());
        return -1;
    }
    return 0;
}

QoreAbstractModule* QoreModuleManager::loadUserModuleFromPath(ExceptionSink& xsink, ExceptionSink& wsink,
        const char* path, const char* feature, QoreProgram* tpgm, bool reexport, QoreProgram* mpgm,
        QoreProgram* path_pgm, unsigned load_opt, int warning_mask, const QoreModuleFoundIn* found_in) {
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    // a module Program that is not handed on is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<ReferenceHolder<QoreProgram>> pholder_release(pholder);
    assert(feature);
    printd(5, "QoreModuleManager::loadUserModuleFromPath() path: '%s' feature: '%s' tpgm: %p ('%s') path_pgm: %p "
        "('%s')\n", path, feature, tpgm, tpgm && qore_program_ops(tpgm).parseGetScriptDir() ? qore_program_ops(tpgm).parseGetScriptDir() : "n/a",
        path_pgm, path_pgm && qore_program_ops(path_pgm).parseGetScriptDir() ? qore_program_ops(path_pgm).parseGetScriptDir() : "n/a");

    if (checkBlacklist(xsink, feature)) {
        return nullptr;
    }

    // a library module that code that is not trusted loads into a Program container of its own is parsed and
    // initialized with the container's code and parse defines: it is not library code
    // any manager, also a trusted (governed) one, as for process-wide registrations (qore#7737, qore#7745): a module
    // that replaces a module of the module path, or that a governed loader chose, carries the loader's manager (its
    // interrupts, limits and isolation domain) to every later user of the module
    const bool untrusted_container = mpgm && qore_caller_is_untrusted_module_loader();
    // a module from the process-wide module path is library code: it is initialized with no sandbox provenance
    std::string trusted_path;
    // a module in a directory of library code is read as library code, also when it is loaded into a container of
    // code that is not trusted, where it is not library code (qore#7518)
    bool library_file;
    // whether the path leads to the module that the search for the name loads
    bool searched;
    const bool library_load = isLibraryModuleLoad(path, feature, trusted_path, found_in, library_file, searched);
    const bool trusted = !untrusted_container && library_load;
    // a trusted build of library code loads only library code: the walk of the restrictions of the calling code stops
    // at its barrier, so it would add none to a module that is not library code (qore#7860)
    if (!trusted && qore_runtime_in_library_trusted_build()) {
        xsink.raiseException("MODULE-LOAD-ERROR", "module '%s' is not library code, so it cannot be loaded in a "
            "trusted build of library code", feature ? qore_msg_text(feature).c_str() : qore_msg_path(path).c_str());
        return nullptr;
    }
    // the file that was found to be library code is the file that is read; the module keeps the path that it was
    // found by in a directory of the process-wide module path (its script path, its file name and its errors are those
    // of that path), and otherwise the canonical path judged (qore#7319)
    const char* open_path = library_file ? trusted_path.c_str() : nullptr;
    if (trusted && !(found_in && found_in->process_path)) {
        path = open_path;
    }
    // code that is not trusted cannot replace a library module with a module from elsewhere, nor with one in a
    // container of its own; a private module has a name of its own
    bool tenant_chosen;
    QoreSandboxManager* owner;
    qore_program_id_t owner_pgm_id;
    if (checkShadowingLoad(xsink, path, feature, trusted, tenant_chosen, owner, owner_pgm_id,
            untrusted_container ? ((load_opt & QMLO_PRIVATE) ? QSL_PRIVATE_CONTAINER : QSL_CONTAINER) : QSL_LOAD,
            found_in, library_file)) {
        return nullptr;
    }
    // recorded on the module when it is registered
    QoreModuleLoadFrameHelper load_frame(feature, trusted, tenant_chosen, owner, owner_pgm_id);
    // whether the module is parsed with its own options (qore#6874), decided before the barrier below hides the loader
    const bool own_options = qore_module_load_gets_own_options(trusted, found_in, searched);
    load_frame.setOwnOptions(own_options);
    // the modules that a library module requires inherit nothing from the code loading it (qore#6874); a module loaded
    // into a Program container keeps the previous rule (see get_masked_module_parse_options())
    QoreLibraryModuleLoadScope library_scope(own_options && !mpgm);
    // a library module loaded into a container reads its resources beneath its directory of library code
    if (library_file && !trusted) {
        std::string dir(trusted_path);
        size_t sep = dir.find_last_of("/\\");
        if (sep != std::string::npos) {
            dir.resize(sep ? sep : 1);
            load_frame.setLibraryRoot(dir.c_str());
        }
    }
    // library code loaded by code that is not trusted does not take what that code chose (see below); checked before
    // the barrier is set
    // as checkShadowingLoad() (qore#7737); also code that trusted code loads it for: the restricted target of a
    // parse or module load in another Program (qore#7908)
    const bool untrusted_loader = trusted && qore_caller_or_switch_target_is_untrusted_module_loader();
    // a dependency of a library AOT module loaded before the module's initialization, outside a Program container:
    // required by the library module's compiled code, not by the code that loads the library module (qore#6874)
    const bool library_dependency = !trusted && !mpgm && qore_module_load_is_library_aot_dependency();
    // such a dependency that is not library code (not in the module path) runs, as the library module does, with no
    // restrictions and no sandbox of the code loading the library module, and is used by every caller: code that is
    // not trusted cannot have code that it did not choose either run so for it, unless it can load native code, which
    // no sandbox governs either, as the AOT image of such a dependency, which is refused to it otherwise (see
    // loadBinaryModuleFromPathIntern()); the library module can be loaded once code that may do so has loaded it
    // (qore#6874)
    if (library_dependency && !qore_caller_may_load_native_code()) {
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(feature), "cannot load module '%s' from "
            "path '%s', which a library AOT module requires: the module is not library code (it is not in the module "
            "path), and code that a sandbox governs or whose functional domains are restricted can have such a "
            "module loaded for a library module only where it can load native code", feature,
            qore_msg_path(path).c_str());
        return nullptr;
    }
    QoreModuleInitSandboxBarrierHelper init_barrier(trusted, library_dependency);
    if (init_barrier.failed()) {
        xsink.outOfMemory();
        return nullptr;
    }

    QoreParseCountContextHelper pcch;

    // Find the best program to inherit options from
    QoreProgram* p = tpgm ? tpgm : path_pgm;
    if (!p) {
        p = mpgm;
        if (!p) {
            p = getProgram();
        }
    }

    // parse options for the module: those inherited from the current program, if any, with the module parse option
    // mask applied, disabling style and types options already set with USER_MOD_PO
    const QoreModuleParseOptionMask load_mask = getLoadParseOptionMask();
    // the restrictions that the mask adds and that the module would not have without it
    QoreParseOptions mask_added;
    QoreParseOptions po = USER_MOD_PO
        | get_masked_module_parse_options(p, PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS, load_mask, &mask_added, mpgm);
    mask_added &= ~QoreParseOptions(USER_MOD_PO);

    const char* td = p ? qore_program_ops(p).parseGetScriptDir() : nullptr;

    // a module that is not library code has the restrictions of the code on the call stack, locked (qore#7860); not a
    // dependency of a library AOT module loaded before the module's initialization (see above; qore#6874)
    QoreParseOptions caller_restrictions;
    QoreParseOptions caller_positive;
    if (q_module_caller_restrictions(own_options || library_dependency, caller_restrictions, caller_positive,
            xsink)) {
        return nullptr;
    }
    po |= caller_restrictions;
    // and none of the capabilities of the Program that it takes its options from that that code lacks (qore#8119)
    q_module_strip_caller_capabilities(po, caller_restrictions, caller_positive);

    if (mpgm) {
        // a container Program that was locked before keeps its lock of all options
        const bool was_locked = qore_program_private::optionsLocked(*mpgm);
        qore_program_private::forceReplaceParseOptions(*mpgm, po);
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, was_locked);
        // the restrictions that the mask added, named in the error of a directive that conflicts with them
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
    } else {
        pholder = mpgm = new QoreProgram(po);
        // before the module's code is parsed and its requirements are loaded
        setModuleOwnerProgram(*mpgm, feature);
        // the only lock that the new Program can have is that of the same restrictions (qore#7860)
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, false);
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
        mpgm->setScriptPath(path);
        // The module's Program has its own defines only (Qore's builtin defines and those that the module sets): not
        // those of the requiring Program, as when the module is loaded from its AOT .qmod (qore#5810).  It inherits
        // the reexport-marked symbol imports and the parent's %prepend-module-path / %append-module-path lists (see
        // qore_program_private::inheritModulePathLists), so the module's own nested %requires(reexport) dependencies
        // resolve against the same module search surface the importer established.
        if (trusted) {
            qore_program_private::get(*mpgm)->library_module = true;
            // the closures that its initialization creates can run as deferred module initialization (qore#6337)
            qore_module_init_set_program(mpgm);
        }
        if (p) {
            // library code loaded by code that is not trusted does not resolve its own dependencies, optional
            // dependencies and child modules through that code's module paths; a library module's own Program has only
            // library code's own
            const bool from_untrusted = untrusted_loader && !qore_program_private::get(*p)->library_module;
            // only trusted code can mark imports for re-export (see Program::importClass())
            qore_program_private::inheritParseImports(*mpgm, *p, &xsink);
            // library code that code that is not trusted loads takes only the directories that the host added, not
            // those that that code added (qore#7908)
            if (!library_dependency) {
                qore_program_private::inheritModulePathLists(*mpgm, *p, from_untrusted);
            }
        }
        if (library_dependency) {
            // a dependency of a library AOT module, which the library module's code requires, resolves its own
            // dependencies in the directories that it was found with (those of the library module's path scope, and
            // those of the Program given for the search, which is none for code that is not trusted): not in the
            // directories that the code loading the library module added itself, which would bind the library
            // module, which every caller uses, to modules of that code's choice (qore#6874, qore#7908)
            qore_program_private::inheritModulePathLists(*mpgm, path_pgm);
        }
    }
    // See loadSeparatedModule(): source-module constant initialization must inherit the caller's sandbox.
    // nor a dependency of a library AOT module, which the library module's code requires, not the code that loads
    // the library module: it is shared by every caller of the library module, as the library module is, whose calls
    // into it are governed by their callers as calls into the library module are; it does not carry the manager of
    // the code that happened to load the library module first to them (qore#6874)
    inherit_module_sandbox_manager(*mpgm, p, trusted || library_dependency);
    // inherit execution mode from parent program
    // an explicitly requested mode applies to the module's Program as to a child Program (issue #5687); a module
    // loaded without a requesting Program takes the mode requested for the process
    qore_program_private::get(*mpgm)->inheritExecMode(p ? qore_program_private::get(*p) : nullptr);
    // issue #3592: add feature to module container program immediately
    if (qore_program_private::get(*mpgm)->addUserFeature(feature)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; feature '%s' is already loaded in "
            "this Program container", qore_msg_path(path).c_str(), feature);
        return nullptr;
    }

    //printd(5, "QoreModuleManager::loadUserModuleFromPath(path: '%s') cwd: '%s' tpgm: %p po: " QLLD
    //  " allow-injection: %s tpgm allow-injection: %s pgm allow-injection: %s\n", path, td ? td : "n/a", tpgm, po,
    //  po & PO_ALLOW_INJECTION ? "true" : "false",
    //  (tpgm ? tpgm->getParseOptions() & PO_ALLOW_INJECTION : 0) ? "true" : "false",
    //  mpgm->getParseOptions() & PO_ALLOW_INJECTION ? "true" : "false");

    // note: the module will contain a normalized path which will be used for parsing
    std::unique_ptr<QoreUserModule> mi(new QoreUserModule(pholder.release(), td, path, feature, load_opt,
        warning_mask));
    // a module that fails to load is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<std::unique_ptr<QoreUserModule>> mi_release(mi);
    mi->addParseOptionMask(load_mask);

    td = mi->getFileName();
    //printd(5, "QoreModuleManager::loadUserModuleFromPath() normalized path: '%s'\n", td);

    // under a sandbox policy, a module that is not read as library code is checked before anything about it is
    // told: a missing file that the policy denies is denied (qore#7518)
    if (!open_path && q_source_read_policy_applies()) {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh && !smh->checkFilesystemAccess(td, QSEC_READ, &xsink)) {
            return nullptr;
        }
    }
    if (!QoreDir::file_exists(open_path ? open_path : td)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; the module doesn't exist",
            qore_msg_path(td).c_str());
        return nullptr;
    }

    if (module_load_check(td)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; recursive module dependency "
            "detected", qore_msg_path(td).c_str());
        return nullptr;
    }
    ON_BLOCK_EXIT(module_load_clear, td);

    ModuleReExportHelper mrh(mi.get(), reexport);
    QoreUserModuleDefContextHelper qmd(feature, path, mpgm, xsink, QMRL_HELD);

    {
        ModuleLoadMapHelper mlmh(feature, xsink);
        // the module's own code is parsed under the mask in this block
        QoreModuleMaskAddedClearHelper mask_added_clear(mi->getProgram());

        // issue #3212: warning mask
        qore_program_private::get(*mi->getProgram())->parseFile(td, &xsink, &wsink, warning_mask, false, open_path);
    }

    if (xsink) {
        xsink.appendLastDescription(" (while loading user module \"%s\" from path \"%s\")", feature,
            qore_msg_path(path).c_str());
    }

    return setupUserModule(xsink, mi, qmd, load_opt, warning_mask);
}

QoreAbstractModule* QoreModuleManager::loadUserModuleFromSource(ExceptionSink& xsink, ExceptionSink& wsink,
        const char* path, const char* feature, QoreProgram* tpgm, const char* src, bool reexport, QoreProgram* mpgm,
        int warning_mask) {
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    // a module Program that is not handed on is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<ReferenceHolder<QoreProgram>> pholder_release(pholder);
    assert(feature);
    //printd(5, "QoreModuleManager::loadUserModuleFromSource() path: %s feature: %s tpgm: %p\n", path, feature, tpgm);

    if (checkBlacklist(xsink, feature)) {
        return nullptr;
    }

    // a trusted build of library code loads only library code: the walk of the restrictions of the calling code stops
    // at its barrier, so it would add none to a module that is not library code (qore#7860)
    if (qore_runtime_in_library_trusted_build()) {
        xsink.raiseException("MODULE-LOAD-ERROR", "module '%s' is not library code, so it cannot be loaded in a "
            "trusted build of library code", feature ? qore_msg_text(feature).c_str() : qore_msg_path(path).c_str());
        return nullptr;
    }
    // source text is never library code; loaded while library code is initialized, it is governed by the sandbox of
    // the code that loaded that, if it is not trusted
    QoreModuleInitSandboxBarrierHelper init_barrier(false);
    if (init_barrier.failed()) {
        xsink.outOfMemory();
        return nullptr;
    }
    // code that is not trusted cannot use source text to replace a library module
    bool tenant_chosen;
    QoreSandboxManager* owner;
    qore_program_id_t owner_pgm_id;
    if (checkShadowingLoad(xsink, path, feature, false, tenant_chosen, owner, owner_pgm_id)) {
        return nullptr;
    }
    // recorded on the module when it is registered
    QoreModuleLoadFrameHelper load_frame(feature, false, tenant_chosen, owner, owner_pgm_id);

    QoreParseCountContextHelper pcch;

    // Find the best program to inherit options from
    QoreProgram* p = tpgm;
    if (!p) {
        p = mpgm;
        if (!p) {
            p = getProgram();
        }
    }

    // parse options for the module: those inherited from the current program, if any, with the module parse option
    // mask applied, disabling style and types options already set with USER_MOD_PO
    const QoreModuleParseOptionMask load_mask = getLoadParseOptionMask();
    // the restrictions that the mask adds and that the module would not have without it
    QoreParseOptions mask_added;
    QoreParseOptions po = USER_MOD_PO
        | get_masked_module_parse_options(p, PO_REQUIRE_TYPES, load_mask, &mask_added, mpgm);
    mask_added &= ~QoreParseOptions(USER_MOD_PO);

    // a module that is not library code has the restrictions of the code on the call stack, locked (qore#7860)
    QoreParseOptions caller_restrictions;
    QoreParseOptions caller_positive;
    if (q_module_caller_restrictions(false, caller_restrictions, caller_positive, xsink)) {
        return nullptr;
    }
    po |= caller_restrictions;
    // and none of the capabilities of the Program that it takes its options from that that code lacks (qore#8119)
    q_module_strip_caller_capabilities(po, caller_restrictions, caller_positive);

    if (mpgm) {
        // a container Program that was locked before keeps its lock of all options
        const bool was_locked = qore_program_private::optionsLocked(*mpgm);
        qore_program_private::forceReplaceParseOptions(*mpgm, po);
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, was_locked);
        // the restrictions that the mask added, named in the error of a directive that conflicts with them
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
    } else {
        pholder = mpgm = new QoreProgram(po);
        // before the module's code is parsed and its requirements are loaded
        setModuleOwnerProgram(*mpgm, feature);
        // the only lock that the new Program can have is that of the same restrictions (qore#7860)
        q_module_lock_caller_restrictions(*mpgm, caller_restrictions, false);
        qore_program_private::setModuleMaskAddedParseOptions(*mpgm, mask_added);
        // the module's Program from now on, also while it is initialized (qore#7077)
        qore_program_private::get(*mpgm)->module_program.store(true, std::memory_order_release);
        mpgm->setScriptPath(path);
        // The module's Program has its own defines only (Qore's builtin defines and those that the module sets): not
        // those of the requiring Program, as when the module is loaded from its AOT .qmod (qore#5810).  It inherits
        // the reexport-marked symbol imports and the parent's %prepend-module-path / %append-module-path lists (see
        // qore_program_private::inheritModulePathLists), so the module's own nested %requires(reexport) dependencies
        // resolve against the same module search surface the importer established.
        if (p) {
            qore_program_private::inheritParseImports(*mpgm, *p, &xsink);
            qore_program_private::inheritModulePathLists(*mpgm, *p);
        }
    }
    // inherit execution mode from parent program
    // an explicitly requested mode applies to the module's Program as to a child Program (issue #5687); a module
    // loaded without a requesting Program takes the mode requested for the process
    qore_program_private::get(*mpgm)->inheritExecMode(p ? qore_program_private::get(*p) : nullptr);
    // issue #3592: add feature to module container program immediately
    if (qore_program_private::get(*mpgm)->addUserFeature(feature)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "cannot load user module '%s'; feature '%s' is already loaded in " \
            "this Program container", qore_msg_path(path).c_str(), feature);
        return nullptr;
    }

    std::unique_ptr<QoreUserModule> mi(new QoreUserModule(pholder.release(), nullptr, path, feature, QMLO_NONE));
    // a module that fails to load is destroyed without the module manager mutex
    UnlockedModuleProgramRelease<std::unique_ptr<QoreUserModule>> mi_release(mi);
    mi->addParseOptionMask(load_mask);

    ModuleReExportHelper mrh(mi.get(), reexport);

    QoreUserModuleDefContextHelper qmd(feature, path, mpgm, xsink, QMRL_HELD);

    {
        // run initialization unlocked
        ModuleLoadMapHelper mlmh(feature, xsink);
        // the module's own code is parsed under the mask in this block
        QoreModuleMaskAddedClearHelper mask_added_clear(mi->getProgram());

        mi->getProgram()->parse(src, path, &xsink, &wsink, warning_mask);
    }

    if (xsink) {
        xsink.appendLastDescription(" (while loading user module \"%s\" from source with given path \"%s\")", feature,
            qore_msg_path(path).c_str());
    }

    return setupUserModule(xsink, mi, qmd);
}

static qore_binary_module_desc_t get_binary_module_desc(void* ptr, const char* feature) {
    QoreStringMaker sym("%s_qore_module_desc", feature);
    sym.replaceAll("-", "_");
    return (qore_binary_module_desc_t)dlsym(ptr, sym.c_str());
}

int QoreModuleManager::loadAOTBinaryModuleDependencies(ExceptionSink& xsink, const char* module_path,
        const std::vector<std::string>& dependencies, QoreProgram* path_pgm,
        const std::vector<QoreModuleDependencyRestriction>* restrictions, int64 relief_dom,
        const std::vector<std::string>* post_header_dependencies, int64 restricted_dom, std::string* failed_dep) {
    // a record whose requests before the module's header could not be recorded exactly (QMDR_INEXACT) relieves no
    // dependency, neither with the module's declared domains nor with a relief in effect from a module loading it,
    // whatever its other fields say: what the module requests before its header can depend on where it is loaded
    // (qore#6386, qore#6351; fail-closed)
    if (restrictions) {
        for (const QoreModuleDependencyRestriction& entry : *restrictions) {
            if (entry.flags & QMDR_INEXACT) {
                relief_dom = 0;
                restricted_dom = static_cast<int64>(QDOM_ALL);
                break;
            }
        }
    }
    // the dependencies of a library module are required by its code, which has its own options, not by the Program
    // given for their module search path (qore#6874)
    QoreLibraryAOTDependencyHelper library_dependency_helper;
    // the directory of the module, for its dependencies required by a relative path, set at the first of them
    std::string module_dir;
    bool module_dir_set = false;
    // loads one dependency, with the restrictions that the module's code gives it, if known
    auto load_dep = [&](const std::string& dep, const QoreParseOptions* dep_restrictions) -> int {
        // a dependency that the module's source requires only after its header, which removes the domains that the
        // header declares from the restrictions of the module's Program, inherits the restrictions without them; any
        // other inherits them: one that it requires before its header, and one that its parse did not request (in
        // code that a conditional excludes); the restrictions are those of the Program that the dependency inherits
        // from: the one loading the module, or the current one for a run-time load (qore#6351)
        // a module that the record lists as requested before the header (QMDR_BEFORE_HEADER) is never relieved, also
        // if the list of post-header dependencies names it (qore#6386)
        bool post_header = relief_dom && post_header_dependencies
            && std::find(post_header_dependencies->begin(), post_header_dependencies->end(), dep)
                != post_header_dependencies->end()
            && (!restrictions || std::find_if(restrictions->begin(), restrictions->end(),
                [&dep](const QoreModuleDependencyRestriction& r) {
                    return r.module == dep && (r.flags & QMDR_BEFORE_HEADER);
                }) == restrictions->end());
        // a relief in effect from a module loading this one does not cover the domains that this module restricts
        // itself; the relief applies to the load of the dependency only, which has its feature name: a request by
        // path names the module's file
        QoreString dep_feature(dep.c_str());
        // the module's source requires a module by a relative path from its own directory (its Program's script
        // directory): so does its AOT image, not from the directory of the Program loading it, which that Program's
        // code chooses, also code that is not trusted, whose choice a dependency of a library module is not (qore#6874)
        QoreString dep_path(dep.c_str());
        if (strchrs(dep.c_str(), "./\\")) {
            get_feature_from_path(dep_feature);
            if (module_path && !q_absolute_path(dep.c_str())) {
                if (!module_dir_set) {
                    // the module's directory: "." for a module path without a directory
                    const char* sep = q_find_last_path_sep(module_path);
                    module_dir = !sep ? std::string(".") : (sep == module_path ? std::string(1, QORE_DIR_SEP)
                        : std::string(module_path, sep - module_path));
                    module_dir_set = true;
                }
                q_normalize_path(dep_path, module_dir.c_str());
                // a directory that cannot be resolved leaves the path relative, which the load would resolve from the
                // Program loading the module again (fails closed)
                if (!q_absolute_path(dep_path.c_str())) {
                    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(dep.c_str()), "cannot load module "
                        "'%s', which AOT module '%s' requires by a relative path: the directory of the module cannot be "
                        "resolved", dep.c_str(), qore_msg_path(module_path).c_str());
                    return -1;
                }
            }
        }
        QoreAOTDependencyReliefHelper dependency_relief(path_pgm ? path_pgm : getProgram(), dep_feature.c_str(),
            post_header ? relief_dom : 0, restricted_dom);
        // the restrictions that the module's code gives the dependency (qore#6406) and those that the modules loading
        // this one give it, without the domains that its header removes from its Program's restrictions for the
        // dependency (qore#6351); the restrictions of its own code after its header are not removed
        QoreModuleDependencyRestrictionHelper restriction_helper(dep_restrictions ? *dep_restrictions
            : QoreParseOptions(), post_header ? (relief_dom & ~restricted_dom) : 0);
        // only the load of this dependency is marked as a dependency of a library AOT module (qore#6874)
        QoreLibraryAOTDependencyFeatureHelper library_dependency_feature(dep_feature.c_str());
        // Resolve native symbols before dlopen without importing private
        // dependencies into the host. A source module imports these into its
        // own Program, not the caller; generated AOT init does the same.
        // Importing here can collide with unrelated host declarations even
        // when the dependency is absent from the module's public surface.
        // Preserve the caller's module search path and sandbox context.
        loadModuleIntern(xsink, xsink, dep_path.c_str(), nullptr, false,
            MOD_OP_NONE, nullptr, nullptr, nullptr, QMLO_NONE, QP_WARN_MODULES,
            nullptr, path_pgm);
        if (xsink) {
            // the module that cannot be loaded, for a load of an optional-module variant (qore#7005); not one that is
            // refused to this load, nor one whose initialization failed with restrictions, as in
            // qore_aot_module_init_v3()
            if (failed_dep) {
                const QoreAbstractModule* dmi = findModuleUnlocked(dep_feature.c_str());
                if (!dmi || (!isModuleRefused(*dmi, nullptr)
                        && !(dmi->isInitFailed() && dmi->isInitFailureRestricted()))) {
                    *failed_dep = dep_feature.c_str();
                }
            }
            return -1;
        }
        return 0;
    };

    // the modules that the module's directives loaded first, in the order of the directives, each with the options
    // that the module's code gave it at its directive, as its source loads them (qore#6406): the modules that they
    // require are loaded by them, with the same options; a module that is loaded already is not loaded again,
    // whatever its restrictions, as for the source
    // a module that a module declaring functional domains requested before its header, in any form
    // (QMDR_BEFORE_HEADER), or every module of a record whose requests before the header could not be recorded
    // exactly (QMDR_INEXACT), is loaded here too, with the restrictions of the loading code, before the module's
    // initialization removes the declared domains from them, as its source loads it (qore#6386)
    if (restrictions) {
        for (size_t i = 0; i < restrictions->size(); ++i) {
            const QoreModuleDependencyRestriction& entry = (*restrictions)[i];
            const std::string& dep = entry.module;
            if (i && !(i % 10) && qore_check_cancel(&xsink, "AOT binary module dependency loading")) {
                return -1;
            }
            if (!(entry.flags & (QMDR_BEFORE_HEADER | QMDR_INEXACT))
                    && std::find(dependencies.begin(), dependencies.end(), dep) == dependencies.end()) {
                continue;
            }
            if (load_dep(dep, &entry.options)) {
                return -1;
            }
        }
    }
    for (size_t i = 0; i < dependencies.size(); ++i) {
        if (i && !(i % 10) && qore_check_cancel(&xsink, "AOT binary module dependency loading")) {
            return -1;
        }
        if (load_dep(dependencies[i], nullptr)) {
            return -1;
        }
    }
    return 0;
}

//! True when the caller asked for module files to be checked before they are mapped.
/** Off by default, and read once: the check costs a whole-file hash (measured at ~5 ms/MB
    on macOS), which a process loading a hundred modules would pay on every start.
*/
static bool qore_verify_module_signatures() {
    static constinit QoreLazyValue<bool> rv_setting([]() -> bool {
        QoreEnvironmentValue v_holder("QORE_VERIFY_MODULE_SIGNATURES");
        const char* v = v_holder.c_str();
        return v && *v && strcmp(v, "0");
    });
    const bool rv = rv_setting.get();
    return rv;
}

#ifdef __linux__
// the parts of the ELF headers that the check of a module file reads; <elf.h> is not included, as its macros clash with
// the declarations of the LLVM headers in the single compilation unit
namespace {
constexpr unsigned QORE_MODFILE_EI_NIDENT = 16;
constexpr unsigned QORE_MODFILE_EI_CLASS = 4;
constexpr unsigned QORE_MODFILE_EI_DATA = 5;
constexpr unsigned char QORE_MODFILE_ELFCLASS32 = 1;
constexpr unsigned char QORE_MODFILE_ELFCLASS64 = 2;
constexpr unsigned char QORE_MODFILE_ELFDATA2LSB = 1;
constexpr unsigned char QORE_MODFILE_ELFDATA2MSB = 2;
constexpr uint32_t QORE_MODFILE_PT_LOAD = 1;
constexpr uint32_t QORE_MODFILE_PT_NOTE = 4;
//! the size of the header of an ELF note (namesz, descsz, type)
constexpr uint64_t QORE_MODFILE_NOTE_HEADER_SIZE = 12;
//! the most notes of a note segment that are read for the module flags notes; a module has a few (its build ID, GNU
//! properties, ABI tags, the module flags)
constexpr unsigned QORE_MODFILE_MAX_NOTES = 256;

struct QoreModFileElf64Ehdr {
    unsigned char e_ident[QORE_MODFILE_EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct QoreModFileElf64Phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

struct QoreModFileElf32Ehdr {
    unsigned char e_ident[QORE_MODFILE_EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct QoreModFileElf32Phdr {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
};

static_assert(sizeof(QoreModFileElf64Ehdr) == 64 && sizeof(QoreModFileElf64Phdr) == 56, "the ELF64 headers have the sizes of the format");
static_assert(sizeof(QoreModFileElf32Ehdr) == 52 && sizeof(QoreModFileElf32Phdr) == 32, "the ELF32 headers have the sizes of the format");
}

//! Reads the module flags from the "Qore" notes of a note segment of a module file (qore#8402)
/** @param fd the module file
    @param seg_off the offset of the segment in the file
    @param len the size of the segment; the caller has checked that it is in the file
    @param seg_align the alignment of the segment
    @param module_flags the flags of the module flags notes are added to this

    Reads each note header with pread() into objects on the stack, so nothing is allocated, nothing throws, and a
    segment of any size is read; only the name and the first word of the description of a note of the size of a module
    flags note are read.  A note that does not fit in the segment, or that cannot be read, ends the scan of the segment;
    the notes of other owners are skipped, and the scan ends after QORE_MODFILE_MAX_NOTES notes, so that a hostile
    segment of empty notes cannot make it read the file a few bytes at a time.

    @return true if a module flags note was found
*/
static bool qore_read_module_flags_notes(int fd, uint64_t seg_off, uint64_t len, uint64_t seg_align,
        uint32_t& module_flags) {
    bool found = false;
    static constexpr char note_name[] = "Qore";
    // the name and the description of a note in a segment aligned to 8 bytes start at offsets aligned to 8 bytes,
    // as for .note.gnu.property, and at offsets aligned to 4 bytes in all other segments (gABI)
    const uint64_t align = seg_align == 8 ? 8 : 4;
    auto note_align = [align](uint64_t v) -> uint64_t {
        return (v + align - 1) & ~(align - 1);
    };
    uint64_t pos = 0;
    for (unsigned n = 0; n < QORE_MODFILE_MAX_NOTES && len - pos >= QORE_MODFILE_NOTE_HEADER_SIZE; ++n) {
        uint32_t hdr[3];
        if (pread(fd, hdr, sizeof(hdr), (off_t)(seg_off + pos)) != (ssize_t)sizeof(hdr)) {
            break;
        }
        uint32_t namesz = hdr[0];
        uint32_t descsz = hdr[1];
        uint32_t type = hdr[2];
        uint64_t name_offset = pos + QORE_MODFILE_NOTE_HEADER_SIZE;
        if ((uint64_t)namesz > len - name_offset) {
            break;
        }
        uint64_t desc_offset = note_align(name_offset + namesz);
        if (desc_offset > len || (uint64_t)descsz > len - desc_offset) {
            break;
        }
        if (namesz == sizeof(note_name) && type == QORE_MODULE_FLAGS_NOTE_TYPE && descsz >= sizeof(uint32_t)) {
            char name[sizeof(note_name)];
            uint32_t flags;
            if (pread(fd, name, sizeof(name), (off_t)(seg_off + name_offset)) == (ssize_t)sizeof(name)
                    && !memcmp(name, note_name, sizeof(note_name))
                    && pread(fd, &flags, sizeof(flags), (off_t)(seg_off + desc_offset)) == (ssize_t)sizeof(flags)) {
                module_flags |= flags;
                found = true;
            }
        }
        uint64_t next = note_align(desc_offset + descsz);
        if (next <= pos || next > len) {
            break;
        }
        pos = next;
    }
    return found;
}

//! Checks the program headers of an ELF file of the native class against the size of the file
/** \a Ehdr and \a Phdr are the header types of the class of the file.  Reads from \a fd with pread() into objects on
    the stack, so nothing is allocated and nothing throws.

    @return 0 if the headers fit in the file, -1 with \a err set if not, and -2 if they cannot be read
*/
template <typename Ehdr, typename Phdr>
static int qore_check_elf_headers(int fd, uint64_t size, QoreString& err, uint32_t& module_flags) {
    Ehdr eh;
    if (size < sizeof(eh)) {
        err.sprintf("the file is shorter (%llu bytes) than its ELF header (%llu bytes)", (unsigned long long)size,
            (unsigned long long)sizeof(eh));
        return -1;
    }
    ssize_t rc = pread(fd, &eh, sizeof(eh), 0);
    if (rc != (ssize_t)sizeof(eh)) {
        return -2;
    }
    // a file with other sizes of the entries is for dlopen() to refuse
    if (eh.e_phnum == 0 || eh.e_phentsize != sizeof(Phdr)) {
        return 0;
    }
    uint64_t ph_end = (uint64_t)eh.e_phoff + (uint64_t)eh.e_phnum * sizeof(Phdr);
    if ((uint64_t)eh.e_phoff > size || ph_end > size) {
        err.sprintf("the program headers of the ELF file (offset %llu, %u entries) do not fit in the file (%llu bytes)",
            (unsigned long long)eh.e_phoff, (unsigned)eh.e_phnum, (unsigned long long)size);
        return -1;
    }
    for (unsigned i = 0; i < eh.e_phnum; ++i) {
        Phdr ph;
        rc = pread(fd, &ph, sizeof(ph), (off_t)((uint64_t)eh.e_phoff + (uint64_t)i * sizeof(Phdr)));
        if (rc != (ssize_t)sizeof(ph)) {
            return -2;
        }
        // dlopen() maps the file contents of a loadable segment; a page beyond the end of the file is a SIGBUS when
        // the code or data on it is read
        if (ph.p_type == QORE_MODFILE_PT_LOAD && ph.p_filesz) {
            uint64_t off = (uint64_t)ph.p_offset;
            uint64_t filesz = (uint64_t)ph.p_filesz;
            if (off > size || filesz > size - off) {
                err.sprintf("the file is truncated: loadable segment %u of the ELF file covers bytes %llu to %llu, "
                    "and the file has %llu bytes", i, (unsigned long long)off,
                    (unsigned long long)(off + filesz), (unsigned long long)size);
                return -1;
            }
        }
        // the module flags notes (qore#8402): a note segment that cannot be read is no module flags note
        if (ph.p_type == QORE_MODFILE_PT_NOTE && ph.p_filesz && (uint64_t)ph.p_offset <= size
                && (uint64_t)ph.p_filesz <= size - (uint64_t)ph.p_offset) {
            // a linker can merge notes aligned to 4 bytes into a segment aligned to 8 bytes with .note.gnu.property
            // (gold does): the notes of such a segment are read again aligned to 4 bytes if no module flags note was
            // found, which reads the 8-byte aligned GNU property notes before them the same way (their name ends at
            // an offset aligned to 8 bytes and the size of their descriptions is a multiple of 8)
            if (!qore_read_module_flags_notes(fd, (uint64_t)ph.p_offset, (uint64_t)ph.p_filesz,
                    (uint64_t)ph.p_align, module_flags) && ph.p_align == 8) {
                qore_read_module_flags_notes(fd, (uint64_t)ph.p_offset, (uint64_t)ph.p_filesz, 4, module_flags);
            }
        }
    }
    return 0;
}

//! Checks that the loadable segments of a binary module file are in the file, before dlopen() maps it (qore#7804)
/** dlopen() maps the segments of a shared object from their offsets and sizes in its program headers: for a file that
    was cut short (a partial write, a bad copy, a build interrupted) the pages beyond the end of the file are mapped
    all the same, and the process dies with SIGBUS inside dlopen() or the first time that code of the module runs,
    without a diagnostic.  The headers are checked against the size of the file first, on one open descriptor of a
    regular file (the size and the headers are of the same file), so that the module is refused with an exception, or
    replaced by its source when one can be loaded, as for any other module that cannot be loaded.

    A file that is not an ELF file is not checked: dlopen() refuses it.  One of another class or byte order than the
    process is refused, as not every dynamic loader checks them (musl's does not).  A file that is changed in place
    between this check and dlopen() is not protected: that takes write access to the module's directory.

    The module flags of the module's "Qore" notes (QORE_MODULE_FLAGS_NOTE_TYPE, qore#8402) are read in the same pass.

    @param path the module file about to be opened
    @param err receives a description when the file is damaged
    @param module_flags the module flags of the file are added to this

    @return 0 if the file is intact or cannot be checked, -1 with \a err set if it is damaged
*/
static int qore_check_module_file_segments(const char* path, QoreString& err, uint32_t& module_flags) {
    std::unique_ptr<FILE, int (*)(FILE*)> fp(qore_open_regular_file(path), fclose);
    if (!fp) {
        // not a regular file, or it cannot be opened: for the later steps to report
        return 0;
    }
    int fd = fileno(fp.get());
    struct stat sb;
    if (fstat(fd, &sb) || !S_ISREG(sb.st_mode) || sb.st_size < 0) {
        return 0;
    }
    uint64_t size = (uint64_t)sb.st_size;
    unsigned char ident[QORE_MODFILE_EI_NIDENT];
    if (size < sizeof(ident) || pread(fd, ident, sizeof(ident), 0) != (ssize_t)sizeof(ident)
        || memcmp(ident, "\177ELF", 4)) {
        // too short to tell, or not an ELF file: dlopen() reports it
        return 0;
    }
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    const unsigned char native_data = QORE_MODFILE_ELFDATA2LSB;
#else
    const unsigned char native_data = QORE_MODFILE_ELFDATA2MSB;
#endif
    const unsigned char native_class = sizeof(void*) == 8 ? QORE_MODFILE_ELFCLASS64 : QORE_MODFILE_ELFCLASS32;
    // a file of another class or byte order cannot be loaded in this process: it is refused here, as not every
    // dynamic loader refuses it (musl's reads the headers of the file as its own class and byte order, and maps it)
    if (ident[QORE_MODFILE_EI_CLASS] != native_class || ident[QORE_MODFILE_EI_DATA] != native_data) {
        err.sprintf("the ELF file is of class %u and byte order %u, and this process loads files of class %u and "
            "byte order %u", (unsigned)ident[QORE_MODFILE_EI_CLASS], (unsigned)ident[QORE_MODFILE_EI_DATA],
            (unsigned)native_class, (unsigned)native_data);
        return -1;
    }
    int rc;
    if (native_class == QORE_MODFILE_ELFCLASS64) {
        rc = qore_check_elf_headers<QoreModFileElf64Ehdr, QoreModFileElf64Phdr>(fd, size, err, module_flags);
    } else {
        rc = qore_check_elf_headers<QoreModFileElf32Ehdr, QoreModFileElf32Phdr>(fd, size, err, module_flags);
    }
    if (rc == -2) {
        // a read of a regular file failed: it cannot be told that the file is intact, so it is not loaded
        err.sprintf("the file cannot be read: %s", strerror(errno));
        return -1;
    }
    return rc;
}
#endif

//! Checks that a binary module file is intact before dlopen() maps it.
/** macOS signs every dylib -- the linker attaches an ad-hoc signature -- and on Apple
    Silicon the kernel SIGKILLs a process that maps a page whose signature no longer
    validates.  A `.qmod` damaged on disk (a partial write, a bad copy, a build interrupted
    mid-write) therefore kills the loading process outright, with no diagnostic: the signal
    arrives inside dlopen(), before anything here can report which file was at fault, and
    SIGKILL cannot be caught.  Verifying first turns that into an ordinary
    LOAD-MODULE-ERROR naming the file.

    It is opt-in because the check hashes the whole file, so making it unconditional would
    add hundreds of milliseconds to the start of any process that loads many modules.  The
    cost is only worth paying when something is already wrong -- which is exactly when a
    user, faced with an unexplained "Killed: 9", turns it on.

    Nothing here is macOS-specific in principle; it is implemented only there because that
    is the platform whose kernel kills the process rather than letting dlopen() fail.

    @param path the module file about to be opened
    @param err receives a description when the file cannot be verified

    @return 0 when the file is intact or cannot be checked on this platform, -1 with @a err
    set when it is not
*/
static int qore_check_module_file_integrity(const char* path, QoreString& err) {
    if (!qore_verify_module_signatures()) {
        return 0;
    }
#ifdef __APPLE__
    CFStringRef cf_path = CFStringCreateWithCString(nullptr, path, kCFStringEncodingUTF8);
    if (!cf_path) {
        return 0;
    }
    ON_BLOCK_EXIT(CFRelease, cf_path);
    CFURLRef url = CFURLCreateWithFileSystemPath(nullptr, cf_path, kCFURLPOSIXPathStyle, false);
    if (!url) {
        return 0;
    }
    ON_BLOCK_EXIT(CFRelease, url);

    SecStaticCodeRef code = nullptr;
    OSStatus rc = SecStaticCodeCreateWithPath(url, kSecCSDefaultFlags, &code);
    if (rc != noErr) {
        // an unsigned file is not evidence of damage: report only what we can stand behind
        return 0;
    }
    ON_BLOCK_EXIT(CFRelease, code);

    rc = SecStaticCodeCheckValidity(code, kSecCSDefaultFlags, nullptr);
    if (rc == noErr) {
        return 0;
    }
    err.sprintf("the file's code signature does not match its contents (OSStatus %d); the "
        "file is damaged -- reinstall the module.  Loading it would be fatal: macOS kills "
        "a process that maps a page failing signature validation, without a diagnostic",
        (int)rc);
    return -1;
#else
    (void)path;
    (void)err;
    return 0;
#endif
}

std::string QoreModuleManager::optionalModuleVariantPath(const char* path, const std::set<std::string>& missing) {
    std::string rv(path);
    if (rv.size() > 5 && !strcasecmp(rv.c_str() + rv.size() - 5, ".qmod")) {
        rv.resize(rv.size() - 5);
    }
    rv += ".without";
    for (const std::string& name : missing) {
        rv += '-';
        rv += name;
    }
    rv += ".qmod";
    return rv;
}

QoreAbstractModule* QoreModuleManager::loadBinaryModuleFromPath(ExceptionSink& xsink, const char* path,
        const char* feature, bool reexport, QoreProgram* mpgm, QoreProgram* path_pgm,
        unsigned load_opt, qore_binary_module_desc_t mod_desc, bool source_available, ExceptionSink* wsink,
        int warning_mask, const char* found_path, const QoreModuleFoundIn* found_in, bool& name_taken) {
    // the feature is the module's, also for its optional-module variants, whose file names name it with a suffix
    QoreString feature_str;
    if (!feature) {
        feature_str = path;
        feature = get_feature_from_path(feature_str);
    }
    // a reference of the module's Program for a load of a variant of the module; the load below takes the caller's
    if (mpgm) {
        mpgm->ref();
    }
    ReferenceHolder<QoreProgram> variant_pgm(mpgm, &xsink);
    std::string failed_dep;
    QoreAbstractModule* m = loadBinaryModuleFromPathIntern(xsink, path, feature, reexport, mpgm, path_pgm, load_opt,
        mod_desc, source_available, wsink, warning_mask, found_path, found_in, nullptr, &failed_dep, name_taken);
    if (m || found_path || name_taken) {
        return m;
    }
    // a module that the module's code requires, which its initialization loads, is named by the exception
    if (failed_dep.empty()) {
        failed_dep = qore_binary_load_error_missing_module(xsink, feature, true);
        if (failed_dep.empty()) {
            return nullptr;
        }
    }
    // an AOT module that requires a module that cannot be loaded is loaded from its variant compiled without the
    // module (qcc --without-module), if there is one beside it: the variant was compiled with the module's
    // %try-module request for the module failed, so it is the module as its source is without the module, and its
    // source does not have to be parsed (qore#7005); a variant is used only if the modules that it was compiled
    // without are exactly the ones that cannot be loaded, which the variant's metadata records
    std::set<std::string> missing;
    while (missing.insert(failed_dep).second) {
        std::string variant_path = optionalModuleVariantPath(path, missing);
        if (!q_path_is_readable(variant_path.c_str())) {
            break;
        }
        // a variant of a build tree is compiled from the module's sources like the module itself, and is out of date
        // when one of them has changed since it was compiled, as the module is (see qore_build_aot_module_is_stale()):
        // it is not loaded then, and the module's source is loaded instead, if any (qore#9306); it is checked with
        // the directory of the variant as the source directory, which only a variant without a dependency file uses:
        // the directory where the variant was found, which holds the module's source when the variant is a link
        // beside it, as the module's own .qmod is
        {
            std::string variant_dir = variant_path;
            const char* dsep = q_find_last_path_sep(variant_dir.c_str());
            variant_dir = dsep ? variant_dir.substr(0, dsep - variant_dir.c_str()) : std::string(".");
            std::string stale_source;
            // the check has a sink of its own: xsink holds the module's error, which the check would take for its
            // own (a cancellation) and report the variant as up to date
            ExceptionSink stale_xsink;
            bool stale = qore_build_aot_module_is_stale(variant_path.c_str(), variant_dir, feature,
                path_pgm ? path_pgm : mpgm, stale_source, stale_xsink);
            if (stale_xsink) {
                xsink.assimilate(stale_xsink);
                break;
            }
            if (stale) {
                printd(1, "QoreModuleManager::loadBinaryModuleFromPath() '%s': the variant '%s' is out of date: its "
                    "source '%s' has changed since it was compiled\n", path, variant_path.c_str(),
                    stale_source.c_str());
                // the module's own error is kept, followed by why the variant was not loaded
                xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(variant_path.c_str()), "AOT module "
                    "variant '%s' for feature '%s' is out of date: its source '%s' has changed since it was "
                    "compiled; rebuild the AOT module", qore_msg_path(variant_path.c_str()).c_str(), feature,
                    qore_msg_path(stale_source.c_str()).c_str());
                break;
            }
        }
        ExceptionSink variant_xsink;
        QoreModuleLoadSinkGuard variant_xsink_guard(variant_xsink);
        failed_dep.clear();
        QoreProgram* vpgm = *variant_pgm;
        if (vpgm) {
            vpgm->ref();
        }
        // a variant found by the module search is judged where the module was found, by its own file name there
        QoreModuleFoundIn variant_found_in;
        if (found_in) {
            variant_found_in = *found_in;
            variant_found_in.rel = optionalModuleVariantPath(found_in->rel.c_str(), missing);
        }
        QoreAbstractModule* vm = loadBinaryModuleFromPathIntern(variant_xsink, variant_path.c_str(), feature,
            reexport, vpgm, path_pgm, load_opt, nullptr, source_available, wsink, warning_mask, nullptr,
            found_in ? &variant_found_in : nullptr, &missing, &failed_dep, name_taken);
        if (name_taken) {
            // the error of the module is not the result of the load, which starts again
            assert(!vm && !variant_xsink);
            QoreModuleLoadDroppedExceptions::drop(xsink);
            return nullptr;
        }
        if (vm) {
            printd(1, "QoreModuleManager::loadBinaryModuleFromPath() '%s': loaded the variant '%s'\n", path,
                variant_path.c_str());
            QoreModuleLoadDroppedExceptions::drop(xsink);
            return vm;
        }
        // the variant also requires a module that cannot be loaded: the variant without both is tried; any other
        // error of the variant is kept after the error of the module so that the fallback warning or load error
        // names the variant and why it was refused, and the module's source is loaded instead, if any
        if (failed_dep.empty()) {
            failed_dep = qore_binary_load_error_missing_module(variant_xsink, feature, true);
        }
        printd(1, "QoreModuleManager::loadBinaryModuleFromPath() '%s': variant '%s' not loaded\n", path,
            variant_path.c_str());
        if (failed_dep.empty() || missing.count(failed_dep)) {
            xsink.assimilate(variant_xsink);
            break;
        }
        QoreModuleLoadDroppedExceptions::drop(variant_xsink);
    }
    return nullptr;
}

QoreAbstractModule* QoreModuleManager::loadBinaryModuleFromPathIntern(ExceptionSink& xsink, const char* path,
        const char* feature, bool reexport, QoreProgram* mpgm, QoreProgram* path_pgm,
        unsigned load_opt, qore_binary_module_desc_t mod_desc, bool source_available, ExceptionSink* wsink,
        int warning_mask, const char* found_path, const QoreModuleFoundIn* found_in,
        const std::set<std::string>* variant_missing, std::string* failed_dep, bool& name_taken) {
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    QoreModuleInfo mod_info;

    // set the module's name in thread-local data so that any namespaces created when the module is loaded can be
    // appropriately tagged
    QoreString feature_str;
    if (!feature) {
        feature_str = path;
        feature = get_feature_from_path(feature_str);
    }

    if (checkBlacklist(xsink, feature)) {
        return nullptr;
    }

    // a module from the process-wide module path is library code: it is initialized with no sandbox provenance
    // a module that the loader uses in place of the one it found (this build's module for a link into another build,
    // qore#7030) is library code if the module found is: it is chosen by the build of the library, not by the code
    // loading it, and its path is canonical
    std::string trusted_path;
    bool library_file;
    // whether the path leads to the module that the search for the name loads, or to its variant
    bool searched;
    const bool trusted = isLibraryModuleLoad(found_path ? found_path : path, feature, trusted_path, found_in,
        library_file, searched, variant_missing);
    // a trusted build of library code loads only library code: the walk of the restrictions of the calling code stops
    // at its barrier, so it would add none to a module that is not library code (qore#7860)
    if (!trusted && qore_runtime_in_library_trusted_build()) {
        xsink.raiseException("MODULE-LOAD-ERROR", "module '%s' is not library code, so it cannot be loaded in a "
            "trusted build of library code", feature ? qore_msg_text(feature).c_str() : qore_msg_path(path).c_str());
        return nullptr;
    }
    // the file that was found to be library code is the file that is read and loaded; the module keeps the path that
    // it was found by in a directory of the process-wide module path (its file name and its errors are those of that
    // path), and otherwise the canonical path judged; this build's module of a link into another build keeps its own
    // path (qore#7030, qore#7319)
    const char* open_path = (trusted && !found_path) ? trusted_path.c_str() : path;
    if (trusted && !found_path && !(found_in && found_in->process_path)) {
        path = open_path;
    }
    // code that is not trusted cannot replace a library module with a module from elsewhere
    bool tenant_chosen;
    QoreSandboxManager* owner;
    qore_program_id_t owner_pgm_id;
    if (checkShadowingLoad(xsink, path, feature, trusted, tenant_chosen, owner, owner_pgm_id, QSL_LOAD, found_in,
            library_file)) {
        return nullptr;
    }
    // the reference to the sandbox that checkShadowingLoad() returns is handed over to the load frame below; it is
    // released if the load is refused before
    ReferenceHolder<QoreSandboxManager> owner_holder(owner, nullptr);
    if (!trusted && !qore_caller_may_load_native_code()) {
        // native code is trusted code: no sandbox governs it, so code that is not trusted cannot have the process map
        // native code that it chose (qore#6776); a compiled module with its source next to it is loaded as a source
        // module instead, by the caller's fallback to the source (see loadModuleIntern())
        module_load_last_policy_refused = true;
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path), "cannot load binary module '%s': "
            "code that a sandbox governs or whose functional domains are restricted can load native code only from "
            "the module path (see the trust model of native code in the sandboxing documentation)",
            qore_msg_path(path).c_str());
        return nullptr;
    }
    // recorded on the module when it is registered; takes over the reference of owner
    QoreModuleLoadFrameHelper load_frame(feature, trusted, tenant_chosen, owner_holder.release(), owner_pgm_id);
    // whether the module is parsed with its own options (qore#6874), decided before the barrier hides the loader
    const bool own_options = qore_module_load_gets_own_options(trusted, found_in, searched);
    load_frame.setOwnOptions(own_options);
    // the modules that a library module requires inherit nothing from the code loading it (qore#6874)
    QoreLibraryModuleLoadScope library_scope(own_options);
    // library code loaded by code that is not trusted does not resolve its dependencies through the module paths of
    // that code; checked before the barrier is set
    // as checkShadowingLoad() (qore#7737); also code that trusted code loads it for: the restricted target of a
    // parse or module load in another Program (qore#7908)
    if (trusted && path_pgm && !qore_program_private::get(*path_pgm)->library_module
            && qore_caller_or_switch_target_is_untrusted_module_loader()) {
        path_pgm = nullptr;
    }
    QoreModuleInitSandboxBarrierHelper init_barrier(trusted,
        !trusted && !mpgm && qore_module_load_is_library_aot_dependency());
    if (init_barrier.failed()) {
        xsink.outOfMemory();
        return nullptr;
    }

    QoreModuleNameContextHelper mnch(feature);

#ifndef _Q_WINDOWS
    // a binary module is a regular file: reading or mapping a FIFO or a device with the name of one would block the
    // loader with the module manager's mutex held (a file that does not exist is left to dlopen() to report).  The
    // check is by path, as are the reads that follow (the metadata reader, which checks again through
    // qore_open_regular_file(), the integrity check and dlopen()): replacing the file between them takes write access
    // to the module's directory, which can plant code in the module path anyway, so it is no boundary to defend here
    {
        struct stat sb;
        if (!stat(open_path, &sb) && !S_ISREG(sb.st_mode)) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
                "cannot load qore module '%s': it is not a regular file", qore_msg_path(path).c_str());
            return nullptr;
        }
    }
#endif

    // must happen before dlopen(): on macOS an invalid signature is fatal inside dlopen()
    {
        QoreString integrity_err;
        if (qore_check_module_file_integrity(open_path, integrity_err)) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
                "cannot load qore module '%s': %s", qore_msg_path(path).c_str(),
                qore_msg_detail(integrity_err.c_str()));
            return nullptr;
        }
    }

    // qcc stores the metadata of an AOT module -- its name, its dependencies, and the optional modules that were
    // unavailable when it was compiled -- in a section of its image, which is read before the module is mapped
    QoreAOTModuleFileInfo aot_info;
    std::string aot_info_error;
    QoreAOTModuleInfoStatus aot_info_status = qoreAOTReadModuleInfo(open_path, aot_info, aot_info_error);
    if (aot_info_status == QoreAOTModuleInfoStatus::INVALID) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
            "cannot load binary module '%s': %s", qore_msg_path(path).c_str(), qore_msg_detail(aot_info_error.c_str()));
        return nullptr;
    }
    bool have_aot_info = aot_info_status == QoreAOTModuleInfoStatus::FOUND;

    // the module flags of the module's ELF notes (qore#8402)
    uint32_t module_flags = 0;
#ifdef __linux__
    // before the module is mapped (or its dependencies are loaded for it): a file that was cut short is refused here,
    // as dlopen() would map pages that are not in it and the process would die with SIGBUS (qore#7804).  The reader
    // of the AOT metadata above, which reads the file and does not map it, names a truncated section more exactly
    {
        QoreString segments_err;
        if (qore_check_module_file_segments(open_path, segments_err, module_flags)) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
                "cannot load qore module '%s': %s", qore_msg_path(path).c_str(),
                qore_msg_detail(segments_err.c_str()));
            return nullptr;
        }
    }
#endif

    // an AOT module compiled against other builtin API metadata (a builtin class, function or constant whose
    // functional domains, flags or signature have changed since) can have the old metadata built into its code, so it
    // is out of date: the caller loads its source instead, or it is not loaded (qore#7183)
    if (have_aot_info && aot_info.builtin_api_identity != qore_builtin_api_identity) {
        xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(path), "AOT module '%s' was compiled against "
            "other builtin API metadata (builtin API identity '%s') than this Qore library has ('%s'): the functional "
            "domains, flags or signature of a builtin class, function or constant that it may use have changed since "
            "it was compiled; rebuild the AOT module", qore_msg_path(path).c_str(),
            aot_info.builtin_api_identity.c_str(),
            qore_builtin_api_identity);
        return nullptr;
    }

    // an optional-module variant is used only if it was compiled without exactly the modules that cannot be loaded
    // (qore#7005): otherwise it is another module than the one that the source is now
    if (variant_missing) {
        std::set<std::string> recorded;
        if (have_aot_info) {
            for (const std::string& spec : aot_info.unavailable_optional_modules) {
                recorded.insert(spec.substr(0, spec.find_first_of(" \t<>=!")));
            }
        }
        if (!have_aot_info || recorded != *variant_missing) {
            auto join = [](const std::set<std::string>& names) -> std::string {
                std::string rv;
                for (const std::string& name : names) {
                    if (!rv.empty()) {
                        rv += ", ";
                    }
                    rv += "'" + name + "'";
                }
                return rv.empty() ? std::string("none") : rv;
            };
            xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(path), "AOT module variant '%s' was "
                "compiled without the optional modules %s, but the modules that cannot be loaded are %s; rebuild the "
                "AOT module", qore_msg_path(path).c_str(), join(recorded).c_str(), join(*variant_missing).c_str());
            return nullptr;
        }
    }

    // until the module is mapped, its dependencies are found as its initialization finds them, and as a source
    // module finds them: with its own %prepend-module-path and %append-module-path directories (written by qcc in
    // its metadata) around the lists of the Program loading it; a dependency found without them is another module
    // than the one it was compiled against, which the check below reports as out of date, and the source module
    // is loaded instead
    // the directories of a module that is not library code that code that is not trusted loads, or that is loaded for
    // such code (a restricted target Program), are that code's choice, as its Program records them once it exists
    // (inheritAOTModulePathLists()): a dependency found there is not library code either (qore#7908)
    std::unique_ptr<QoreModulePathScope> path_scope;
    if (have_aot_info && (!aot_info.prepended_module_paths.empty() || !aot_info.appended_module_paths.empty())) {
        const bool tenant_dirs = !trusted && (qore_caller_or_switch_target_is_untrusted_module_loader()
            || (path_pgm && qore_program_code_is_untrusted(path_pgm)));
        path_scope = std::make_unique<QoreModulePathScope>(path_pgm, aot_info.prepended_module_paths,
            aot_info.appended_module_paths, tenant_dirs);
    }

    // an AOT module compiled when a module requested with %try-module was unavailable takes the branch for the
    // module being unavailable, so it is stale once the module can be loaded
    if (have_aot_info && !aot_info.unavailable_optional_modules.empty()) {
        std::string available;
        const bool stale = findAvailableOptionalModule(xsink, aot_info.unavailable_optional_modules, path_pgm,
            available);
        if (xsink) {
            return nullptr;
        }
        // the search releases the lock while it loads a module; it stays held from here until the name of this module
        // is reserved below, or by the load of the source module
        // a load that replaces a registered module does not get here (see isNameTaken())
        assert(!(load_opt & QMLO_REINJECT));
        if (isNameTaken(feature)) {
            name_taken = true;
            return nullptr;
        }
        if (checkBlacklist(xsink, feature)) {
            return nullptr;
        }
        if (stale) {
            if (source_available) {
                xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(path), "AOT module '%s' was "
                    "compiled when optional module '%s' was not available, but it is available now; rebuild the "
                    "binary module", qore_msg_path(path).c_str(), available.c_str());
                return nullptr;
            }
            // without the source module, the binary module is loaded, but the missing functionality is always
            // reported, as for a broken %try-child-module
            SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("AOT module '%s' was compiled when "
                "optional module '%s' was not available, but it is available now, and no source module was "
                "found; the binary module is loaded without the functionality that requires the optional module; "
                "rebuild the binary module", qore_msg_path(path).c_str(), available.c_str()));
            qore_report_module_load_warning(xsink, wsink != &xsink ? wsink : nullptr, warning_mask, true,
                "BINARY-MODULE-STALE", feature, desc.release());
        }
        if (xsink) {
            return nullptr;
        }
    }

    std::unique_ptr<ModuleLoadMapHelper> preload_guard;
    if (have_aot_info) {
        if (aot_info.module_name != feature) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
                "the AOT module metadata of module '%s' identifies feature '%s', expecting '%s'",
                qore_msg_path(path).c_str(), aot_info.module_name.c_str(), feature);
            return nullptr;
        }
        // Reserve the parent before recursively loading its dependency graph,
        // matching loadBinaryModuleFromDesc()'s cycle and waiter semantics.
        preload_guard = std::make_unique<ModuleLoadMapHelper>(feature, xsink, false);
        // the dependencies are loaded with the restrictions that the module's code gives them (qore#6406); those of a
        // module loaded as library code that its source requires after its header inherit the restrictions of the
        // Program loading it without the domains that it declares in its header, as those of its source do, which its
        // Program loads after the header has removed them (qore#6351); they are searched with the Program of the
        // scope, whose directories, and whether they are the choice of code that is not trusted, the search takes by
        // that Program (qore#7908)
        assert(!path_scope || path_scope->program() == path_pgm);
        // a module found as a link into another build of its source tree is loaded from this build's module
        // (qore#7030): its dependencies required by a relative path are found from where it was found, next to its
        // source, as its source finds them
        if (loadAOTBinaryModuleDependencies(xsink, found_path ? found_path : path, aot_info.dependencies, path_pgm,
                &aot_info.dependency_restrictions, trusted ? aot_info.declared_domains : 0,
                &aot_info.post_header_dependencies, aot_info.restricted_domains, failed_dep)) {
            return nullptr;
        }
        // a module of a build tree is out of date when a module it was compiled with is loaded from another module
        // than the one it was compiled against (one that appeared in a directory searched earlier, for example): the
        // caller then loads its source module, as for any AOT module that cannot be loaded; without a source module
        // the AOT module is loaded, and the warning tells that it must be rebuilt, as for an optional module that is
        // available now
        std::string stale_desc;
        bool stale = checkAOTModuleDependencyFiles(xsink, open_path, feature, aot_info, path_pgm,
            stale_desc);
        if (xsink) {
            return nullptr;
        }
        if (stale) {
            // an error also when no source module can be loaded instead: AOT code compiled against another module
            // than the one loaded for it can misbehave (see design/aot-linked-module-sources.md); an identical copy of
            // the module compiled against is not another module, so it does not get here
            xsink.raiseExceptionArg("AOT-MODULE-STALE", qore_msg_path_node(path), "AOT module '%s' for feature "
                "'%s' is out of date: %s; rebuild the AOT module", qore_msg_path(path).c_str(), feature,
                stale_desc.c_str());
            return nullptr;
        }
    }
    // the module's initialization runs in a Program of its own, which has its directories
    path_scope.reset();

    // with its dependencies loaded, an AOT module is mapped once, resolving all of its symbols; a module without the
    // metadata is mapped lazily so that its descriptor can be read, and an AOT module without it is refused in
    // loadBinaryModuleFromDesc()
    int dlopen_flags = have_aot_info ? QORE_DLOPEN_NOW_FLAGS : QORE_DLOPEN_FLAGS;
    // a module that declares QORE_MODULE_ISOLATED_DEPENDENCIES is opened with its library dependencies isolated from
    // those of other modules where that can be done (qore#8402)
    bool isolated = false;
    if (module_flags & QORE_MODULE_FLAG_ISOLATED_DEPENDENCIES) {
        int isolated_flags = dlopen_flags;
        if (qore_module_isolation_set_flags(isolated_flags)) {
            // a file that is already mapped (preloaded, or a dependency of another object) is returned as it is, in
            // the global scope, whatever the flags: it is not isolated then
            void* mapped = dlopen(open_path, RTLD_LAZY | RTLD_NOLOAD);
            if (mapped) {
                dlclose(mapped);
                printd(1, "loadBinaryModuleFromPath() '%s': not isolated: the file is already mapped\n", open_path);
            } else {
                dlopen_flags = isolated_flags;
                isolated = true;
            }
        }
    }
    void* ptr = dlopen(open_path, dlopen_flags);
    if (!ptr) {
        // on one line: dyld continues its message on indented lines, which made the error, and the
        // BINARY-MODULE-SOURCE-FALLBACK warning made from it, a message of several lines (qore#8039)
        std::string dl_error = qore_dl_error_one_line(dlerror());
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
            have_aot_info ? "error resolving symbols in qore AOT module '%s': %s"
                : "error loading qore module '%s': %s",
            qore_msg_path(path).c_str(), qore_msg_detail(dl_error.c_str()));
        return nullptr;
    }

    DLHelper dlh(ptr);
    if (isolated) {
        // before its initialization, which can ask with qore_module_dependencies_isolated()
        qore_module_isolation_register(ptr);
    }

    if (!mod_desc) {
        // check for new-style module declaration; convert hyphens to underscores for valid C identifier
        mod_desc = get_binary_module_desc(ptr, feature);
    }

    if (mod_desc) {
        mod_desc(mod_info);
        if (have_aot_info && (!mod_info.is_aot
                || mod_info.name != aot_info.module_name
                || mod_info.dependencies != aot_info.dependencies)) {
            ReferenceHolder<QoreHashNode> info(mod_info.info, &xsink);
            mod_info.info = nullptr;
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path),
                "the AOT module metadata of module '%s' does not match its module descriptor",
                qore_msg_path(path).c_str());
            return nullptr;
        }
        // the dependencies were relieved with the domains that the module's metadata record declares (qore#6351):
        // its initialization checks that they are those of its header
        std::unique_ptr<QoreAOTModuleExpectedDomainsHelper> expected_domains;
        if (have_aot_info) {
            expected_domains = std::make_unique<QoreAOTModuleExpectedDomainsHelper>(feature,
                aot_info.declared_domains);
        }
        QoreAbstractModule* m = loadBinaryModuleFromDesc(xsink, &dlh, mod_info, path, feature, reexport,
            pholder.release(), path_pgm, load_opt, preload_guard.get());
        // a qmod that requires the module is compiled with the failed %try-module requests of the module too
        // (qore#6157)
        if (m && have_aot_info) {
            m->setUnavailableOptionalModules(aot_info.unavailable_optional_modules);
        }
        return m;
    }

    // construct a valid C identifier for the error message suggestion
    QoreStringMaker suggested_sym("%s_qore_module_desc", feature);
    suggested_sym.replaceAll("-", "_");
    xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path), "module '%s': modules must implement "
        "the module description function '%s'", qore_msg_path(path).c_str(), suggested_sym.c_str());
    return nullptr;
}

//! The section of a module image that holds its AOT module metadata on this platform, for diagnostics
#ifdef __APPLE__
#define QORE_AOT_MODULE_INFO_CONTAINER "the Mach-O section " QORE_AOT_MODULE_INFO_MACHO_SEGMENT "," \
    QORE_AOT_MODULE_INFO_MACHO_SECTION
#else
#define QORE_AOT_MODULE_INFO_CONTAINER "the ELF note section " QORE_AOT_MODULE_INFO_ELF_SECTION
#endif

QoreAbstractModule* QoreModuleManager::loadBinaryModuleFromDesc(ExceptionSink& xsink, DLHelper* dlh,
        QoreModuleInfo& mod_info, const char* path, const char* feature, bool reexport,
        QoreProgram* mpgm, QoreProgram* path_pgm, unsigned load_opt, ModuleLoadMapHelper* load_guard,
        const std::vector<QoreModuleDependencyRestriction>* dep_restrictions) {
    ReferenceHolder<QoreProgram> pholder(mpgm, &xsink);
    // take info hash immediately, if any
    ReferenceHolder<QoreHashNode> info(mod_info.info, &xsink);
    mod_info.info = nullptr;

    // Save and restore the try-module count so that any parsing triggered by the
    // binary module's init function (e.g., AOT modules re-parsing embedded source)
    // does not corrupt the caller's scanner state.  This matches the pattern used
    // by loadUserModuleFromPath() and loadSeparatedModule().
    QoreParseCountContextHelper pcch;

    // get module name
    if (mod_info.name.empty()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", qore_msg_path_node(path), "module '%s': no feature name "
            "present in module", qore_msg_path(path).c_str());
        return nullptr;
    }

    const char* name = mod_info.name.c_str();

    if (mod_info.is_aot) {
        if (mod_info.aot_abi_version != QORE_AOT_MODULE_ABI_VERSION) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name),
                "AOT module '%s': feature '%s': native ABI version %u is incompatible with runtime version %u; "
                "rebuild the module with the current qcc",
                qore_msg_path(path).c_str(), name, mod_info.aot_abi_version,
                static_cast<unsigned>(QORE_AOT_MODULE_ABI_VERSION));
            return nullptr;
        }
        // the generated code of an AOT module can only run against a libqore with the generated-code contract it was
        // compiled for; see design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity"
        if (mod_info.aot_runtime_identity != qore_aot_runtime_identity) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name),
                "AOT module '%s': feature '%s': the module was compiled for AOT runtime identity '%s', but this Qore "
                "runtime (libqore %s) has AOT runtime identity '%s'; the module's native code was generated for a "
                "different Qore library and cannot be run with this one; rebuild the module with the qcc of this "
                "Qore installation",
                qore_msg_path(path).c_str(), name,
                mod_info.aot_runtime_identity.empty() ? "<none>" : mod_info.aot_runtime_identity.c_str(),
                qore_version_string, qore_aot_runtime_identity);
            return nullptr;
        }
        // qcc stores the metadata of every AOT module it links in a section of the image, and the loader read it
        // before mapping the module (load_guard is set then); an AOT module loaded from a file without it was changed
        // after it was built, and loading it would skip the check for optional modules that have become available
        if (dlh && !load_guard) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name),
                "AOT module '%s': feature '%s': the module has no AOT module metadata (" QORE_AOT_MODULE_INFO_CONTAINER
                "); the file was changed after it was built, for example by a tool that removed the section: "
                "reinstall or rebuild the module", qore_msg_path(path).c_str(), name);
            return nullptr;
        }
    }

    // ensure provided feature matches with expected feature
    if (feature && mod_info.name != feature) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': provides feature "
            "'%s', expecting feature '%s', skipping, rename module to %s.qmod to load", qore_msg_path(path).c_str(),
            name, feature, name);
        return nullptr;
    }

    // get qore module API major number
    if (mod_info.api_major < 0) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': no qore "
            "module API major number", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get qore module API minor number
    if (mod_info.api_minor < 0) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': no qore "
            "module API minor number", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get initialization function
    if (!mod_info.init) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "module init method", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get namespace initialization function
    if (!mod_info.ns_init) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "namespace init method", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get deletion function
    if (!mod_info.del) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "delete method", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get qore module description
    if (mod_info.desc.empty()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "description", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get qore module version
    if (mod_info.version.empty()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "version", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // get qore module author
    if (mod_info.author.empty()) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': missing "
            "author", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // NOTE: no module program is possible to support injections in builtin modules for the moment, since we use the
    // module's "module_ns_init()" function to apply the module's namespace changes to each requesting QoreProgram
    // container. To support injections in builtin modules, we would need to embed a QoreProgram container in the
    // QoreBuiltinModule object, and import the module's changes into that program while supporting injections like
    // we do for user modules
    assert(!mpgm);

    // Reserve this module in the load map before loading dependencies.  A
    // dependency's own ModuleLoadMapHelper unlocks the module-manager mutex
    // while its init code runs; without this reservation, another thread can
    // start loading the same parent module before this thread reaches the
    // parent's own initialization.
    bool dependencies_preloaded = load_guard;
    std::unique_ptr<ModuleLoadMapHelper> owned_load_guard;
    if (!load_guard) {
        owned_load_guard = std::make_unique<ModuleLoadMapHelper>(name, xsink, false);
        load_guard = owned_load_guard.get();
    }

    // Use path_pgm for search-path layering: AOT qmods expose source %requires
    // as binary-module dependencies, and those must honor the importing
    // Program's %prepend-module-path / %append-module-path lists.
    // the modules that an AOT module's directives gave restrictions are loaded as well, also when the descriptor lists
    // no dependency (see loadAOTBinaryModuleDependencies())
    if ((!mod_info.dependencies.empty() || (mod_info.is_aot && dep_restrictions && !dep_restrictions->empty()))
            && !dependencies_preloaded) {
        if (mod_info.is_aot) {
            // a statically linked module has no file of its own (its path is a label)
            if (loadAOTBinaryModuleDependencies(xsink, dlh ? path : nullptr, mod_info.dependencies, path_pgm,
                    dep_restrictions)) {
                return nullptr;
            }
        } else {
            for (size_t i = 0; i < mod_info.dependencies.size(); ++i) {
                if (i && !(i % 10) && qore_check_cancel(&xsink, "binary module dependency loading")) {
                    return nullptr;
                }
                loadModuleIntern(xsink, xsink, mod_info.dependencies[i].c_str(), path_pgm);
                if (xsink) {
                    return nullptr;
                }
            }
        }
    }

    // see if a module with this name is already registered
    QoreAbstractModule* mi = findModuleUnlocked(name);
    if (mi) {
        // if the module is the same, then do not return an error
        if (mi->isPath(path)) {
            return mi;
        }
        if (module_msg_hides_other_loads(path_pgm)) {
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s' is "
                "already registered", qore_msg_path(path).c_str(), name);
            return nullptr;
        }
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s' already "
            "registered by '%s'", qore_msg_path(path).c_str(), name, qore_msg_path(mi->getFileName()).c_str());
        return nullptr;
    }

    if (checkBlacklist(xsink, name)) {
        return nullptr;
    }

    if (!is_module_api_supported(mod_info.api_major, mod_info.api_minor)) {
        QoreStringNode* str = new QoreStringNodeMaker("module '%s': feature '%s': API mismatch, module supports "
            "API %d.%d, however only version", qore_msg_path(path).c_str(), name, mod_info.api_major,
            mod_info.api_minor);

        if (qore_mod_api_list_len > 1)
            str->concat('s');
        // add all supported api pairs to the string
        for (unsigned j = 0; j < qore_mod_api_list_len; ++j) {
            str->sprintf(" %d.%d", qore_mod_api_list[j].major, qore_mod_api_list[j].minor);
            if (j != qore_mod_api_list_len - 1) {
                if (qore_mod_api_list_len > 2) {
                    if (j != qore_mod_api_list_len - 2) {
                        str->concat(",");
                    } else {
                        str->concat(", and");
                    }
                } else {
                    str->concat(" and");
                }
            }
            if (j == qore_mod_api_list_len - 1) {
                str->concat(' ');
                if (qore_mod_api_list_len > 1) {
                    str->concat("are");
                } else {
                    str->concat("is");
                }
                str->concat(" supported");
            }
        }

        printd(5, "QoreModuleManager::loadBinaryModuleFromDesc() error: %s\n", str->c_str());
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), str);
        return nullptr;
    }

    //printd(5, "module_license_str: '%s' license_str: '%s'\n", module_license_str ? module_license_str : "n/a",
    //    license_str.c_str());

    switch (mod_info.license) {
        case QL_GPL: if (mod_info.license_str.empty()) mod_info.license_str = "GPL"; break;
        case QL_LGPL: if (mod_info.license_str.empty()) mod_info.license_str = "LGPL"; break;
        case QL_MIT: if (mod_info.license_str.empty()) mod_info.license_str = "MIT"; break;
        default:
            xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': "
                "invalid qore_module_license symbol (%d)", qore_msg_path(path).c_str(), name, mod_info.license);
            return nullptr;
    }

    if (qore_license != QL_GPL && mod_info.license == QL_GPL) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(name), "module '%s': feature '%s': qore "
            "library initialized with non-GPL license, but module requires GPL", qore_msg_path(path).c_str(), name);
        return nullptr;
    }

    // the declaration state of the module's init function (qore#7832)
    QoreModuleInitEnforcementFrame enforcement_frame(name);
    try {
        assert(q_gettid());
        // Run only module init code without the module-manager mutex; the in-progress
        // reservation remains active so concurrent loads of this module still wait.
        load_guard->unlock();
        assert(mod_info.init);
        printd(5, "QoreModuleManager::loadBinaryModuleFromDesc(%s) %s: calling module_init@%p\n", path,
            name, mod_info.init);
        QoreModuleInitContext ctx;
        ctx.path = path;
        QorePluginModuleHandle plugin_handle(name, path, dlh ? dlh->ptr : nullptr);
        QorePluginModuleInitScope plugin_scope(plugin_handle);
        ctx.plugin_module_handle = plugin_scope.getHandle();
        // an AOT module inherits the restrictions of the Program loading it, as a source module does (#5556)
        QoreAOTModuleInitLoaderHelper aot_loader(path_pgm);
        // the native fast entries that an AOT module's init registers are published when its load is complete
        // (qore#6035)
        QoreAOTPendingFastEntriesHelper aot_fast_entries;
        // the builtin classes that the module commits into namespaces during its initialization can still be given
        // members (as module-jni adds the fields of Java classes); they become reachable when it returns (#6422)
        QoreModuleInitClassesHelper init_classes;
        // a compiled module's own Program is library code only if its own load is, as for a module loaded from source
        // (see loadUserModuleFromPath()); the innermost load in this thread is the module's own (see addModule())
        const QoreModuleLoadFrame* f = module_load_frame;
        const bool own_trusted = f && f->trusted
            && (!strcmp(name, f->feature) || (feature && !strcmp(feature, f->feature)));
        {
            // while the initialization of a compiled module whose own load is not library code runs, no library code
            // is initialized for it, also when the thread is in the initialization of library code that loads it: its
            // Program does not take the library mark, which the code that its initialization runs (the replay of its
            // commands, the loads of its dependencies) would otherwise see (qore#7361)
            QoreUntrustedAOTInitHelper untrusted_init(mod_info.is_aot && !own_trusted);
            // the module can declare the restriction classes that its runtime enforces; the builtins that its init
            // function creates take the declaration (qore#7832)
            QoreModuleInitEnforcementHelper enforcement(enforcement_frame);
            mod_info.init(ctx, xsink);
        }
        if (xsink) {
            return nullptr;
        }
        // nor does it keep a mark that it took otherwise; no code of the module has run yet, as it is initialized when
        // it is applied to a Program (qore#7361)
        if (mod_info.is_aot && qore_is_aot_user_module(name)) {
            QoreProgram* aot_pgm = qore_aot_get_module_pgm(name);
            if (aot_pgm && !own_trusted) {
                qore_program_private::get(*aot_pgm)->library_module = false;
                // nor are the closures of its initialization module-init closures
                qore_module_init_unset_program(aot_pgm);
            }
        }
        init_classes.commit();
        plugin_scope.commit(&xsink);
        if (xsink) {
            return nullptr;
        }
        aot_fast_entries.commit();
    } catch (AbstractException& e) {
        e.convert(&xsink);
        return nullptr;
    }
    load_guard->lock();

    std::unique_ptr<QoreBuiltinModule> bmi(new QoreBuiltinModule(nullptr, path, mod_info,
        dlh ? dlh->release() : nullptr, info, load_opt));
    // the restriction classes that the module declared that its runtime enforces (qore#7832)
    bmi->setEnforcedDomains(enforcement_frame.enforced);
    // an AOT user module has the mask its Program was created with (see qore_aot_module_init_impl())
    if (qore_is_aot_user_module(name)) {
        bmi->addParseOptionMask(getLoadParseOptionMask());
    }
    // record any child modules declared with %try-child-module; for AOT-compiled modules these are
    // delivered by the module description function, since the directive cannot be processed again when the
    // embedded source is parsed (see design/qore-module-structure.md "Child Modules")
    if (!mod_info.child_modules.empty()) {
        bmi->setChildModules(mod_info.child_modules);
    }
    // the direct requirements and the reexports of the module (#7796): an AOT user module has those of the
    // directives of its source, which its image records, and which it loads in its initialization, not in a module
    // context of its own; a binary module has the dependencies that it declares
    if (qore_is_aot_user_module(name)) {
        name_vec_t required, reexported;
        qore_aot_get_module_requirements(name, required, reexported);
        // a module compiled before its image recorded its direct requirements has its recorded dependencies, which
        // can name the "qore" feature and features that are builtin
        for (const std::string& dep : required) {
            if (dep != "qore" && qoreFeatureList.find(dep) == qoreFeatureList.end()) {
                bmi->addModuleRequirement(dep.c_str());
            }
        }
        for (const std::string& dep : reexported) {
            bool dup = false;
            for (const std::string& r : bmi->rmod) {
                if (r == dep) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                bmi->addModuleReExport(dep.c_str());
            }
        }
    } else {
        for (const std::string& dep : mod_info.dependencies) {
            bmi->addModuleRequirement(dep.c_str());
        }
    }
    for (const std::string& dep : mod_info.dependencies) {
        // a dependency is a name or the path of a module file, with or without a version requirement
        std::string dep_name = dep.substr(0, dep.find_first_of("<>= "));
        size_t pos = dep_name.rfind('/');
        if (pos != std::string::npos) {
            dep_name.erase(0, pos + 1);
            dep_name.erase(std::min(dep_name.find('.'), dep_name.size()));
        }
        bmi->mandatory_reqmod.insert(std::move(dep_name));
    }
    mi = bmi.get();
    QMM.addModule(bmi.release());
    // a QoreModuleEnforcementScope can apply the declaration of the registered module (qore#7832)
    qore_module_record_enforced_domains(name, enforcement_frame.enforced);

    ModuleReExportHelper mrh(mi, reexport);

    printd(5, "QoreModuleManager::loadBinaryModuleFromPath(%s) registered '%s'\n", path, name);
    return mi;
}

void QoreModuleManager::delOrig(QoreAbstractModule* mi) {
    while (mi) {
        const char *n = mi->getName();
        //printd(5, "QoreModuleManager::delOrig() mi: %p '%s'\n", mi, mi->getName());

        module_map_t::iterator i = map.find(n);
        assert(i != map.end());
        assert(i->second == mi);

        QoreAbstractModule* next = mi->getNext();
        map.erase(i);
        delete mi;
        mi = next;
    }
}

//! a module Program whose data is cleared at the end of the process
struct QoreModuleProgramInfo {
    //! the name of the module
    std::string name;
    //! the module's Program
    QoreProgram* pgm;
};

struct QoreTeardownDependencies {
    // module -> the modules left that it requires
    std::map<std::string, std::vector<std::string>> required_mods;
    // requiring module -> the modules left that it requires only because they were applied to its Program at run time
    std::map<std::string, strset_t> runtime_required_mods;
    // the native binary modules left
    strset_t native_mods;
};

//! orders the given modules (their Programs, or only their names) so that each comes before the modules that it
//! requires (qore#7432); also the order of the del closures of the AOT modules (orderModulesDependentsFirst())
/** A module requires the modules that it requires directly or through other modules, user modules (loaded from source
    or AOT modules) and binary modules alike, also those recorded at run time
    (QoreModuleManager::getTeardownModuleDependencies()).  Dependencies outside a cycle always outlive it. Within a
    cycle, prefer a module that no remaining module requires statically, as cleanup() does (qore#7451). Ties are
    resolved in the given order.
*/
static void qore_order_module_programs_dependents_first(std::vector<QoreModuleProgramInfo>& mpgms,
        const QoreTeardownDependencies& graph) {
    const size_t n = mpgms.size();
    // the index of each module of the list
    std::map<std::string, size_t> index;
    for (size_t i = 0; i < n; ++i) {
        index.emplace(mpgms[i].name, i);
    }
    // requires[i][j]: module i requires module j, directly or through other modules
    std::vector<std::vector<bool>> requires_mod(n, std::vector<bool>(n, false));
    // Direct static dependencies break ties between mutually reachable modules.
    std::vector<std::vector<bool>> requires_static(n, std::vector<bool>(n, false));
    for (size_t i = 0; i < n; ++i) {
        strset_t reached;
        std::vector<std::string> todo{mpgms[i].name};
        while (!todo.empty()) {
            std::string name = std::move(todo.back());
            todo.pop_back();
            auto direct = graph.required_mods.find(name);
            if (direct == graph.required_mods.end()) {
                continue;
            }
            const auto runtime = graph.runtime_required_mods.find(name);
            for (const std::string& d : direct->second) {
                if (reached.insert(d).second) {
                    todo.push_back(d);
                }
                auto target = index.find(d);
                if (target != index.end()) {
                    requires_mod[i][target->second] = true;
                    if (name == mpgms[i].name && (runtime == graph.runtime_required_mods.end()
                            || !runtime->second.count(d))) {
                        requires_static[i][target->second] = true;
                    }
                }
            }
        }
    }
    std::vector<QoreModuleProgramInfo> ordered;
    ordered.reserve(n);
    std::vector<size_t> left(n);
    for (size_t i = 0; i < n; ++i) {
        left[i] = i;
    }
    while (!left.empty()) {
        // a module is held back only by a module left that requires it and that it does not require: a module of the
        // same cycle does not hold it back; such a module always exists
        size_t pick = left.size();
        for (size_t li = 0; li < left.size(); ++li) {
            const size_t i = left[li];
            bool held = false;
            for (size_t lj = 0; lj < left.size() && !held; ++lj) {
                const size_t j = left[lj];
                held = j != i && requires_mod[j][i] && !requires_mod[i][j];
            }
            if (held) {
                continue;
            }
            if (pick == left.size()) {
                pick = li;  // deterministic fallback for an entirely static cycle
            }
            if (std::none_of(left.begin(), left.end(), [&](size_t j) { return i != j && requires_static[j][i]; })) {
                pick = li;
                break;
            }
        }
        ordered.push_back(std::move(mpgms[left[pick]]));
        left.erase(left.begin() + pick);
    }
    mpgms = std::move(ordered);
}

void QoreModuleManager::orderModulesDependentsFirst(std::vector<std::string>& names) {
    std::vector<QoreModuleProgramInfo> mods;
    mods.reserve(names.size());
    for (const std::string& name : names) {
        mods.push_back({name, nullptr});
    }
    {
        QoreTeardownDependencies graph;
        getTeardownModuleDependencies(graph);
        qore_order_module_programs_dependents_first(mods, graph);
    }
    for (size_t i = 0, e = mods.size(); i < e; ++i) {
        names[i] = std::move(mods[i].name);
    }
}

//! Releases the scoped values and the resources that module code has left in the main thread during the module cleanup
/** While the Programs of all modules exist, as their destructors need them; with a bound of the same kind as the
    release at the start of the library cleanup (see qore_cleanup())
*/
static void release_values_left_by_modules() {
    ExceptionSink xsink;
    QoreReleaseBound cleanup_bound(QoreReleaseBound::RB_THREAD_END);
    QoreReleaseBoundScope cleanup_scope(&cleanup_bound);
    qore_release_main_thread_values(&xsink);
}

// deletes only user modules
void QoreModuleManager::delUser() {
    //md_map.show("md_map");
    //rmd_map.show("rmd_map");

    // every user module, including the originals of reinjected modules; umset holds only the modules that no other
    // user module depends on, which are the first to be deleted in Phase 2
    std::vector<QoreUserModule*> user_modules;
    for (auto& i : map) {
        if (i.second->isUser()) {
            user_modules.push_back(static_cast<QoreUserModule*>(i.second));
        }
    }

    // issue #5164: Phase 0 - run all del callbacks before clearing any module data
    // This ensures del callbacks execute while all module programs (and their TypeInfos) are alive,
    // preventing use-after-free when a del callback accesses a static var whose TypeInfo belongs to
    // a class from a module that would otherwise have been deleted in Phase 2 already
    {
        ExceptionSink xsink;
        for (QoreUserModule* um : user_modules) {
            um->runDelCallback(xsink);
        }
        // AOT user modules are binary modules, deleted after all user modules in cleanup(), but their del closures
        // run here too, while all module data exists (qore#6015)
        qore_aot_run_all_module_del_closures();
    }
    // the values that the del functions have left in this thread
    release_values_left_by_modules();

    // calls into module code take the thread count of the module's Program again from now on, and the threads in
    // module code entered without it leave it first, so that the teardown below waits for every thread in it (see
    // qore_stop_module_uncounted_entries())
    qore_stop_module_uncounted_entries();
    // and no other thread can enter module code from now on; those that are in it are waited for below
    // (an already-entered foreign thread with module_uncounted set promotes via takeModuleThreadCount() using
    // allow_closed_promotion = true so fresh callers remain closed even if delUser() returns below)
    qore_close_module_programs();

    // a foreign thread runs module code that nothing will end: the modules are left as they are (see
    // qore_cleanup() and qore_program_private::leaveForeignThreads())
    if (qore_foreign_threads_in_module_code.load(std::memory_order_acquire)) {
        return;
    }

#ifdef HAVE_SIGNAL_HANDLING
    // the signal handlers that module code set belong to the module's Program; the signal thread runs until the end of
    // the cleanup, so they are removed now: a handler entering a module's Program between the wait for its threads
    // and the clearing of its data below would run module code on data being destroyed.  A handler that is running
    // ends first, with the release of the signal thread's local data after it
    {
        std::vector<QoreProgram*> mpgms;
        qore_get_module_lifetime_programs(mpgms);
        ExceptionSink xsink;
        QSM.removeProgramHandlers(mpgms, &xsink);
    }
#endif

    // issue #5164: Phase 1 - clear namespace data on all user module programs before destroying any modules
    // This ensures static variable destructors run while all module programs are still alive, preventing
    // use-after-free when a shared class's static vars are destroyed by the last module to clear them
    // (which may not be the module that owns the class program)
    // the user modules loaded from source and the AOT user modules (binary modules, deleted in cleanup()) are cleared
    // together, each before the modules that it requires (qore#7432): a module's objects that its static variables
    // hold can be objects of the classes of a module that it requires, whose destructors use the static variables of
    // their own classes (see qore_order_module_programs_dependents_first() for cycles)
    std::vector<QoreModuleProgramInfo> module_programs;
    for (auto& i : map) {
        if (i.second->isUser()) {
            module_programs.push_back({i.first, static_cast<QoreUserModule*>(i.second)->getProgram()});
        } else if (QoreProgram* aot_pgm = qore_aot_get_module_pgm(i.first)) {
            module_programs.push_back({i.first, aot_pgm});
        }
    }
    {
        QoreTeardownDependencies graph;
        getTeardownModuleDependencies(graph);
        qore_order_module_programs_dependents_first(module_programs, graph);
    }
    {
        ExceptionSink xsink;
        for (const QoreModuleProgramInfo& mp : module_programs) {
            QoreProgram* pgm = mp.pgm;
            pgm->waitForTermination();
            // a foreign thread that runs in the Program keeps its data (see qore_program_private::leaveForeignThreads())
            if (qore_program_private::get(*pgm)->leaveForeignThreads()) {
                continue;
            }
            qore_program_private::get(*pgm)->clearNamespaceData(&xsink);
            // and the values that the destructors of the module's data have left in this thread, while the data of the
            // modules that it requires exists
            release_values_left_by_modules();
            // the destructors of the module's data can cancel asynchronous I/O operations for the cleanup, whose
            // onComplete() and references enter the Programs of other modules, also of those whose teardown barrier
            // has passed: that work ends before the next module's Program is waited for (qore#6928)
            qore_module_cleanup_drain_work();
            // the cleanup stopped waiting for work handed over to other threads, which can still run in the Programs of
            // the modules: they are left as they are (see qore_cleanup(), qore#7239)
            if (qore_module_cleanup_abandoned()) {
                return;
            }
        }
        // the AOT user modules that are not in the module map, if any (the data of a Program is cleared once)
        qore_aot_clear_all_module_namespace_data(xsink);
        release_values_left_by_modules();
        qore_module_cleanup_drain_work();
        // the cleanup stopped waiting for work handed over to other threads, which can still run in the Programs of
        // the modules: they are left as they are (see qore_cleanup(), qore#7239)
        if (qore_module_cleanup_abandoned()) {
            return;
        }

        // break the cycles held up by opaque references ('@=') that user module programs own while all module
        // programs are still alive: such a cycle survives the namespace data cleared above, and an object that a
        // module owns can hold objects of the classes of the modules that depend on it, which are deleted before
        // it in Phase 2 (a type that DataProvider creates and a RestSchemaValidator schema object caches through an
        // opaque reference refers to schema objects, for example); breaking the cycle only when the owning module
        // is deleted would run the destructors of those objects after the programs of their classes are gone; in
        // the order of the namespace data above
        for (const QoreModuleProgramInfo& mp : module_programs) {
            // the targets of a Program that a foreign thread runs in are not destroyed under it
            if (!qore_program_private::get(*mp.pgm)->leaveForeignThreads()) {
                qore_program_private::get(*mp.pgm)->clearOpaqueTargets(&xsink);
            }
        }
        // the AOT user modules that are not in the module map, if any (the targets of the others are cleared)
        qore_aot_clear_all_module_opaque_targets(xsink);
        // and what the destructors of these targets have left in this thread, before the modules are deleted
        release_values_left_by_modules();
        qore_module_cleanup_drain_work();
        // the cleanup stopped waiting for work handed over to other threads, which can still run in the Programs of
        // the modules: they are left as they are (see qore_cleanup(), qore#7239)
        if (qore_module_cleanup_abandoned()) {
            return;
        }
    }

    // Phase 2 - delete the user modules and the native binary modules in dependency order
    // - a native binary module (a binary module that is not an AOT module) is deleted first, as soon as no module left
    //   requires it: it can own Programs that it deletes only when it is deleted (the jni module's global context
    //   Program), whose data is not cleared above and can hold objects of the classes of any module imported into
    //   them; deleting it here releases them while the Programs of their classes exist, and while the services that
    //   destructors use (the asynchronous I/O controller and thread pools, stopped after delUser()) still run
    // - a user module is deleted after the user modules requiring it, and not while it is imported into a Program that
    //   still holds data (one that a binary module owns), which can hold objects of its classes
    // - a user module that an AOT user module requires, directly or through other user modules, is left to cleanup(),
    //   as AOT user modules are binary modules deleted there, which can hold objects of its classes; so are the user
    //   modules imported into Programs that still hold data once no other module can be deleted here, and the native
    //   binary modules that AOT modules require
    strset_t left;
    while (true) {
        // the work that the deletion of the last module handed over ends before the next module is deleted
        // (qore#6928)
        qore_module_cleanup_drain_work();
        // the cleanup stopped waiting for work handed over to other threads, which can still run in the Programs of
        // the modules: they are left as they are (see qore_cleanup(), qore#7239)
        if (qore_module_cleanup_abandoned()) {
            return;
        }
        if (deleteUnrequiredNativeModule()) {
            continue;
        }
        // the user modules imported into Programs that still hold data
        strset_t held;
        qore_program_private::getUserFeaturesOfProgramsWithData(held);
        left = getUserModulesLeftForCleanup(held);
        // a user module that no other user module requires
        strset_t::iterator ui = umset.begin();
        while (ui != umset.end() && left.find(*ui) != left.end()) {
            ++ui;
        }
        if (ui != umset.end()) {
            module_map_t::iterator i = map.find((*ui).c_str());
            assert(i != map.end());
            assert(i->second->isUser());
            deleteUserModule(i);
            continue;
        }
        // the user modules left are left to cleanup(), or they are in a dependency cycle or required by one; a cycle
        // is broken by deleting one of its modules
        module_map_t::iterator i = map.end();
        for (module_map_t::iterator j = map.begin(), e = map.end(); j != e; ++j) {
            if (!j->second->isUser() || left.find(j->first) != left.end()) {
                continue;
            }
            if (i == map.end()) {
                i = j;
            }
            if (isInUserModuleDependencyCycle(j->first)) {
                i = j;
                break;
            }
        }
        if (i == map.end()) {
            break;
        }
        printd(5, "QoreModuleManager::delUser() breaking a dependency cycle at '%s'\n", i->first);
        deleteUserModule(i);
    }
    // the work that the deletion of the last module handed over
    qore_module_cleanup_drain_work();
    // the cleanup stopped waiting for work handed over to other threads, which can still run in the Programs of
    // the modules: they are left as they are (see qore_cleanup(), qore#7239)
    if (qore_module_cleanup_abandoned()) {
        return;
    }

#ifdef DEBUG
    // the work that the test hook still holds runs now, after the user modules have been deleted (qore#6928)
    qore_dbg_release_held_module_cleanup_work("the user modules have been deleted", true);
    // and the timer callbacks that a test holds until then
    qore_dbg_module_cleanup_drain_point(QDMCDP_USER_MODULES_DELETED);

    for (module_map_t::iterator i = map.begin(), e = map.end(); i != e; ++i) {
        if (i->second->isUser() && left.find(i->first) == left.end()) {
            printd(0, "QoreModuleManager::delUser() '%s' %p not yet removed\n", i->second->getName(), i->second);

            for (md_map_t::iterator i = md_map.begin(), e = md_map.end(); i != e; ++i) {
                QoreString str("[");
                for (strset_t::iterator si = i->second.begin(), se = i->second.end(); si != se; ++si) {
                    str.sprintf("'%s',", (*si).c_str());
                }
                str.concat("]");

                printd(0, " + md_map '%s' -> %s\n", i->first.c_str(), str.c_str());
            }

            rmd_map.show("rmd_map");

            assert(false);
        }
    }
#endif

    // the dependencies are all released unless user modules are left for cleanup()
    assert(!left.empty() || (md_map.empty() && rmd_map.empty()));
}

strset_t QoreModuleManager::getUserModulesLeftForCleanup(const strset_t& held) {
    strset_t rv;
    std::vector<std::string> pending;
    // the user modules that AOT user modules require
    for (module_map_t::iterator i = map.begin(), e = map.end(); i != e; ++i) {
        if (i->second->isUser() && qore_aot_module_has_dependent(i->first)) {
            pending.push_back(i->first);
        }
    }
    // the user modules applied to the Programs of AOT user modules at run time (issue #6501)
    for (md_map_t::iterator i = aot_user_dep_map.begin(), e = aot_user_dep_map.end(); i != e; ++i) {
        module_map_t::iterator mi = map.find(i->first.c_str());
        if (mi == map.end() || !mi->second->isUser()) {
            continue;
        }
        for (const std::string& aot : i->second) {
            if (map.find(aot.c_str()) != map.end()) {
                pending.push_back(i->first);
                break;
            }
        }
    }
    // the user modules imported into Programs that still hold data
    for (const std::string& name : held) {
        module_map_t::iterator i = map.find(name.c_str());
        if (i != map.end() && i->second->isUser()) {
            pending.push_back(name);
        }
    }
    // add the user modules that they require
    while (!pending.empty()) {
        std::string name = std::move(pending.back());
        pending.pop_back();
        if (!rv.insert(name).second) {
            continue;
        }
        const strset_t* required = rmd_map.getDeps(name);
        if (required) {
            for (const std::string& dep : *required) {
                pending.push_back(dep);
            }
        }
    }
    return rv;
}

bool QoreModuleManager::getBinaryModuleDependencies(module_map_t::const_iterator i, std::vector<std::string>& deps) {
    assert(!i->second->isUser());
    assert(i->second->isBuiltin());
    if (qore_aot_get_module_dependencies(i->first, deps)) {
        return false;
    }
    const QoreBuiltinModule* bm = static_cast<const QoreBuiltinModule*>(i->second);
    if (bm->isAot()) {
        return false;
    }
    deps = bm->getDependencies();
    return true;
}

void QoreModuleManager::getModuleDependencies(const char* name, strset_t& deps) {
    AutoLocker al(mutex);
    module_map_t::const_iterator i = map.find(name);
    if (i == map.end()) {
        return;
    }
    if (i->second->isUser()) {
        // the user modules it requires
        if (const strset_t* user_deps = rmd_map.getDeps(name)) {
            deps.insert(user_deps->begin(), user_deps->end());
        }
        // the binary modules it requires
        for (md_map_t::const_iterator bi = binary_user_dep_map.begin(), e = binary_user_dep_map.end(); bi != e; ++bi) {
            if (bi->second.find(name) != bi->second.end()) {
                deps.insert(bi->first);
            }
        }
        return;
    }
    std::vector<std::string> binary_deps;
    getBinaryModuleDependencies(i, binary_deps);
    deps.insert(binary_deps.begin(), binary_deps.end());
}

void QoreModuleManager::getTeardownModuleDependencies(QoreTeardownDependencies& graph) {
    AutoLocker al(mutex);
    for (module_map_t::iterator i = map.begin(), e = map.end(); i != e; ++i) {
        std::vector<std::string>& req = graph.required_mods[i->first];
        if (i->second->isUser()) {
            const strset_t* deps = rmd_map.getDeps(i->first);
            if (deps) {
                req.assign(deps->begin(), deps->end());
            }
        } else if (getBinaryModuleDependencies(i, req)) {
            graph.native_mods.insert(i->first);
        }
        // the requirements recorded at run time only; a user module's are in rmd_map too, while those of a binary
        // module listed in its own dependencies (those an AOT module was compiled with) are not run time ones, even
        // if they were also recorded at run time
        const bool user = i->second->isUser();
        for (const auto& ri : runtime_dep_map) {
            if (ri.second.find(i->first) != ri.second.end()
                    && (user || std::find(req.begin(), req.end(), ri.first) == req.end())) {
                graph.runtime_required_mods[i->first].insert(ri.first);
            }
        }
    }
    // a user module requiring a binary module
    for (md_map_t::iterator i = binary_user_dep_map.begin(), e = binary_user_dep_map.end(); i != e; ++i) {
        for (const std::string& user : i->second) {
            auto ri = graph.required_mods.find(user);
            if (ri != graph.required_mods.end()) {
                ri->second.push_back(i->first);
            }
        }
    }
    // an AOT module requiring a user module applied to its Program at run time (issue #6501)
    for (md_map_t::iterator i = aot_user_dep_map.begin(), e = aot_user_dep_map.end(); i != e; ++i) {
        if (graph.required_mods.find(i->first) == graph.required_mods.end()) {
            continue;
        }
        for (const std::string& aot : i->second) {
            auto ri = graph.required_mods.find(aot);
            if (ri != graph.required_mods.end()) {
                ri->second.push_back(i->first);
            }
        }
    }
    // a user module requiring a user module applied to its Program at run time that requires it, a cycle that rmd_map
    // does not record (see runtime_importer_map): a requirement at run time only, so that the cycle is broken at the
    // module loaded, whose native modules it then requires in its place (qore#7310)
    for (md_map_t::iterator i = runtime_importer_map.begin(), e = runtime_importer_map.end(); i != e; ++i) {
        if (graph.required_mods.find(i->first) == graph.required_mods.end()) {
            continue;
        }
        for (const std::string& importer : i->second) {
            auto ri = graph.required_mods.find(importer);
            if (ri != graph.required_mods.end()
                    && std::find(ri->second.begin(), ri->second.end(), i->first) == ri->second.end()) {
                ri->second.push_back(i->first);
                graph.runtime_required_mods[importer].insert(i->first);
            }
        }
    }
}

namespace {
//! RAII guard marking a module name as currently being deleted (and deleted) during process teardown (qore#5578)
struct TeardownDeletingScope {
    QoreThreadLock& lock;
    strset_t& deleting;
    strset_t& deleted;
    std::string name;
    std::string orig_name;

    TeardownDeletingScope(QoreThreadLock& l, strset_t& ing, strset_t& ed,
            const char* n, const char* orig = nullptr)
            : lock(l), deleting(ing), deleted(ed), name(n), orig_name(orig ? orig : "") {
        AutoLocker al(lock);
        try {
            deleted.insert(name);
            if (!orig_name.empty()) {
                deleted.insert(orig_name);
            }
            deleting.insert(name);
            if (!orig_name.empty()) {
                deleting.insert(orig_name);
            }
        } catch (...) {
            deleting.erase(name);
            if (!orig_name.empty()) {
                deleting.erase(orig_name);
            }
            throw;
        }
    }

    ~TeardownDeletingScope() {
        AutoLocker al(lock);
        deleting.erase(name);
        if (!orig_name.empty()) {
            deleting.erase(orig_name);
        }
    }
};
}

bool QoreModuleManager::deleteUnrequiredNativeModule() {
    // the modules that the binary modules left and the user modules left require
    strset_t required;
    // the native binary modules left
    std::vector<module_map_t::iterator> native_mods;
    for (module_map_t::iterator i = map.begin(), e = map.end(); i != e; ++i) {
        if (i->second->isUser()) {
            continue;
        }
        std::vector<std::string> deps;
        if (getBinaryModuleDependencies(i, deps)) {
            native_mods.push_back(i);
        }
        required.insert(deps.begin(), deps.end());
    }
    for (md_map_t::iterator i = binary_user_dep_map.begin(), e = binary_user_dep_map.end(); i != e; ++i) {
        for (const std::string& user : i->second) {
            if (map.find(user.c_str()) != map.end()) {
                required.insert(i->first);
                break;
            }
        }
    }
    for (module_map_t::iterator i : native_mods) {
        if (required.find(i->first) == required.end()) {
            printd(5, "QoreModuleManager::deleteUnrequiredNativeModule() deleting '%s'\n", i->first);
            QoreAbstractModule* m = i->second;
            TeardownDeletingScope tds(mutex, teardown_deleting, teardown_deleted, m->getName());
            map.erase(i);
            delete m;
            return true;
        }
    }
    return false;
}

bool QoreModuleManager::isInUserModuleDependencyCycle(const std::string& name) {
    // follows the modules requiring the module until it is found again
    strset_t seen;
    std::vector<std::string> pending;
    const strset_t* dependents = md_map.getDeps(name);
    if (dependents) {
        pending.assign(dependents->begin(), dependents->end());
    }
    while (!pending.empty()) {
        std::string dep = std::move(pending.back());
        pending.pop_back();
        if (dep == name) {
            return true;
        }
        if (!seen.insert(dep).second) {
            continue;
        }
        dependents = md_map.getDeps(dep);
        if (dependents) {
            pending.insert(pending.end(), dependents->begin(), dependents->end());
        }
    }
    return false;
}

void QoreModuleManager::deleteUserModule(module_map_t::iterator i) {
    QoreAbstractModule* m = i->second;
    assert(m->isUser());
    delOrig(m->getNext());
    //printd(5, "QoreModuleManager::deleteUserModule() deleting '%s' %p\n", i->first, m);
    umset.erase(m->getName());
    // a module that a reload replaced is registered under a private name, and the dependencies it shares with the
    // module that replaced it are registered under its original name, which that module now owns: they are removed
    // when that module is deleted
    const char* orig_name = m->getOrigName();
    if (orig_name && map.find(orig_name) != map.end()) {
        orig_name = nullptr;
    }
    // the modules whose Programs it was applied to at run time without a record require the native modules that it
    // requires in its place (qore#7310)
    passNativeRequirementsToImporters(m->getName());
    removeUserModuleDependency(m->getName(), orig_name);
    TeardownDeletingScope tds(mutex, teardown_deleting, teardown_deleted, m->getName(), orig_name);
    map.erase(i);
    delete m;
}

// documented in ModuleInfo.h
void QoreModuleManager::passNativeRequirementsToImporters(const char* name) {
    md_map_t::iterator ii = runtime_importer_map.find(name);
    if (ii == runtime_importer_map.end()) {
        return;
    }
    // the importers that are still loaded
    strset_t importers;
    for (const std::string& importer : ii->second) {
        if (map.find(importer.c_str()) != map.end()) {
            importers.insert(importer);
        }
    }
    runtime_importer_map.erase(ii);
    if (importers.empty()) {
        return;
    }
    // the native binary modules that the module requires; an AOT module, which cleanup() deletes in the order of the
    // requirements made with %requires, is not passed on
    strset_t natives;
    for (const auto& bi : binary_user_dep_map) {
        if (bi.second.find(name) == bi.second.end()) {
            continue;
        }
        module_map_t::iterator mi = map.find(bi.first.c_str());
        std::vector<std::string> deps;
        if (mi != map.end() && !mi->second->isUser() && getBinaryModuleDependencies(mi, deps)) {
            natives.insert(bi.first);
        }
    }
    // the user modules that the module requires
    strset_t users;
    md_map_t::iterator ri = rmd_map.find(name);
    if (ri != rmd_map.end()) {
        users = ri->second;
    }
    for (const std::string& importer : importers) {
        for (const std::string& native : natives) {
            binary_user_dep_map.addDep(native.c_str(), importer.c_str());
        }
        for (const std::string& user : users) {
            if (user != importer && map.find(user.c_str()) != map.end()) {
                runtime_importer_map.addDep(user.c_str(), importer.c_str());
            }
        }
    }
}

//! The deletion rank of a module that cleanup() can delete: the module with the lowest rank is deleted first
/** The rank is given by the role of the module in the dependency graph, never by whether it was loaded from its source
    or from its AOT module (qore#6251): a stale AOT module that falls back to its source (\c AOT-MODULE-STALE,
    \c BINARY-MODULE-SOURCE-FALLBACK) is the same module, with the same requirements, and must be deleted in the same
    order
*/
enum class CleanupRank {
    //! a native binary module: it can own Programs holding objects of the classes of any module loaded
    NATIVE = 0,
    //! a module that a native binary module left needs deleted first: it requires one, maybe indirectly
    NATIVE_DEPENDENT = 1,
    //! another module
    OTHER = 2,
};

void QoreModuleManager::cleanup() {
    QORE_TRACE("ModuleManager::cleanup()");

    {
        ExceptionSink xsink;
        qore_aot_clear_all_module_namespace_data(xsink);
        qore_aot_clear_all_module_opaque_targets(xsink);
    }

    // The modules left are deleted so that the classes of a module outlive every object of them:
    // - a module is deleted only after the modules that require it, which can hold objects of its classes (in the
    //   constants of their Programs, which are released only when the module is deleted): AOT user modules, native
    //   binary modules, and the user modules left by delUser() (see getUserModulesLeftForCleanup())
    // - of the modules that can be deleted, a native binary module (a binary module that is not an AOT module) is
    //   deleted first: it can own Programs that it deletes only when it is deleted (the jni module's global context
    //   Program, for example), which can hold objects of the classes of any module imported into them, user and AOT
    //   modules that no recorded dependency links to the native module; then the modules that a native binary module
    //   left requires (directly or indirectly), as they must be deleted before it; then the other modules
    // - modules of the same rank are deleted in the order of their names; whether a module is a user module or an AOT
    //   module does not matter (qore#6251): a module whose stale AOT module fell back to its source is a user module,
    //   and the order must not depend on how a module was loaded
    // The data of the user and AOT module Programs has been cleared in delUser() and above, while all module Programs
    // existed, and the native binary modules that no module required have been deleted in delUser(); a native binary
    // module left here is required by an AOT module or by a user module left.  A dependency cycle cannot be ordered:
    // one of its modules is deleted before a module that requires it.  It is broken at the module of the lowest rank,
    // and of those, at a module that the modules left require only because it was applied to their Programs at run
    // time (load_module() called from their code, see runtime_dep_map): a module requiring another one with
    // %requires can hold objects of its classes in the constants of its Program, initialized when it is parsed, which
    // a module loaded later from its code cannot have given it.  So a cycle made by a run-time load is broken at the
    // module loaded, and every module required with %requires is still deleted after the modules that require it.
    QoreTeardownDependencies graph;
    auto& required_mods = graph.required_mods;
    auto& runtime_required_mods = graph.runtime_required_mods;
    auto& native_mods = graph.native_mods;
    // module -> the number of modules left that require it
    std::map<std::string, int> dependents;
    // native deps passed on to remaining modules when breaking a cycle, preserved if a late-loaded module triggers
    // a dependency-graph rebuild during teardown (qore#5578)
    std::map<std::string, strset_t> propagated_native_deps;
    auto rebuild_graph = [&]() {
        graph.required_mods.clear();
        graph.runtime_required_mods.clear();
        graph.native_mods.clear();
        getTeardownModuleDependencies(graph);
        for (const auto& pi : propagated_native_deps) {
            auto ri = required_mods.find(pi.first);
            if (ri == required_mods.end()) {
                continue;
            }
            for (const std::string& dep : pi.second) {
                if (dep != pi.first && native_mods.find(dep) != native_mods.end()) {
                    ri->second.push_back(dep);
                }
            }
        }
        dependents.clear();
        for (auto& i : required_mods) {
            dependents.emplace(i.first, 0);
        }
        for (auto& i : required_mods) {
            // a module listed twice is counted once
            strset_t seen;
            for (const std::string& dep : i.second) {
                auto di = dependents.find(dep);
                if (di != dependents.end() && dep != i.first && seen.insert(dep).second) {
                    ++di->second;
                }
            }
            i.second.assign(seen.begin(), seen.end());
        }
    };
    rebuild_graph();
    while (!map.empty()) {
        // the native binary modules left and the modules that require one of them, directly or indirectly
        strset_t native_reach = native_mods;
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& i : required_mods) {
                if (native_reach.find(i.first) != native_reach.end()) {
                    continue;
                }
                for (const std::string& dep : i.second) {
                    if (native_reach.find(dep) != native_reach.end()) {
                        native_reach.insert(i.first);
                        changed = true;
                        break;
                    }
                }
            }
        }
        auto get_rank = [&](module_map_t::iterator j) -> CleanupRank {
            if (native_mods.find(j->first) != native_mods.end()) {
                return CleanupRank::NATIVE;
            }
            if (native_reach.find(j->first) != native_reach.end()) {
                return CleanupRank::NATIVE_DEPENDENT;
            }
            return CleanupRank::OTHER;
        };
        // true if the modules left require the module only because it was applied to their Programs at run time
        auto required_at_run_time_only = [&](const std::string& name) {
            for (const auto& ri : required_mods) {
                if (ri.first == name || std::find(ri.second.begin(), ri.second.end(), name) == ri.second.end()) {
                    continue;
                }
                auto rri = runtime_required_mods.find(ri.first);
                if (rri == runtime_required_mods.end() || rri->second.find(name) == rri->second.end()) {
                    return false;
                }
            }
            return true;
        };
        // true if the module requires itself, directly or indirectly
        auto on_cycle = [&](const std::string& start) {
            strset_t visited;
            std::vector<std::string> work;
            auto add_requires = [&](const std::string& name) {
                auto ri = required_mods.find(name);
                if (ri != required_mods.end()) {
                    work.insert(work.end(), ri->second.begin(), ri->second.end());
                }
            };
            add_requires(start);
            while (!work.empty()) {
                std::string name = std::move(work.back());
                work.pop_back();
                if (name == start) {
                    return true;
                }
                if (visited.insert(name).second) {
                    add_requires(name);
                }
            }
            return false;
        };
        // the module of the lowest rank that no module left requires; if every module left is required by another
        // one, the modules left are in a cycle, which is broken at the module of the lowest rank among the modules
        // that are in a cycle (not one that the modules of a cycle require, like a native module that two modules
        // that load each other at run time require, which must outlive them), and of those, at one that the modules
        // left require only at run time if there is one
        module_map_t::iterator i = map.end();
        CleanupRank rank = CleanupRank::OTHER;
        bool run_time_only = false;
        for (int pass = 0; pass < 2 && i == map.end(); ++pass) {
            strset_t cycle_mods;
            if (pass) {
                for (module_map_t::iterator j = map.begin(), e = map.end(); j != e; ++j) {
                    if (on_cycle(j->first)) {
                        cycle_mods.insert(j->first);
                    }
                }
            }
            for (module_map_t::iterator j = map.begin(), e = map.end(); j != e; ++j) {
                if (!pass) {
                    auto di = dependents.find(j->first);
                    if (di != dependents.end() && di->second) {
                        continue;
                    }
                } else if (!cycle_mods.empty() && cycle_mods.find(j->first) == cycle_mods.end()) {
                    continue;
                }
                CleanupRank r = get_rank(j);
                if (!pass) {
                    if (i == map.end() || r < rank) {
                        i = j;
                        rank = r;
                    }
                    continue;
                }
                bool rto = required_at_run_time_only(j->first);
                if (i == map.end() || r < rank || (r == rank && rto && !run_time_only)) {
                    i = j;
                    rank = r;
                    run_time_only = rto;
                }
            }
        }
        assert(i != map.end());
        printd(5, "QoreModuleManager::cleanup() deleting '%s' (rank %d%s)\n", i->first, static_cast<int>(rank),
            run_time_only ? ", required at run time only" : "");
        // the modules left that require the module (when it is deleted to break a cycle) require the native modules
        // that it requires in its place: their Programs hold the declarations that they imported from it, which can
        // name the classes of those modules, so such a native module is not deleted before them (issue #6501); the
        // other modules that it requires are not passed on, which would change the order in which the other cycles
        // are broken
        {
            const std::string name = i->first;
            auto di = required_mods.find(name);
            if (di != required_mods.end() && !di->second.empty()) {
                for (auto& ri : required_mods) {
                    if (ri.first == name
                            || std::find(ri.second.begin(), ri.second.end(), name) == ri.second.end()) {
                        continue;
                    }
                    for (const std::string& dep : di->second) {
                        if (dep == ri.first || dep == name || native_mods.find(dep) == native_mods.end()
                                || std::find(ri.second.begin(), ri.second.end(), dep) != ri.second.end()) {
                            continue;
                        }
                        auto ci = dependents.find(dep);
                        if (ci == dependents.end()) {
                            continue;
                        }
                        ri.second.push_back(dep);
                        propagated_native_deps[ri.first].insert(dep);
                        ++ci->second;
                    }
                }
            }
        }
        native_mods.erase(i->first);
        if (i->second->isUser()) {
            deleteUserModule(i);
        } else {
            QoreAbstractModule* m = i->second;
            TeardownDeletingScope tds(mutex, teardown_deleting, teardown_deleted, m->getName());
            map.erase(i);
            delete m;
        }
        // If a destructor loaded a new module into map during teardown, rebuild the dependency graph so the
        // late-loaded module is deleted before any provider module it requires (qore#5578).  This detects newly
        // added modules in map (it does not re-scan for new runtime edges between already-loaded modules);
        // teardown_deleting and teardown_reloaded bound reloads so shutdown terminates deterministically.
        // rebuild_graph() reads current QoreModuleManager state (including runtime_importer_map edges updated by
        // passNativeRequirementsToImporters() during deleteUserModule()), so the rebuilt graph reflects all live
        // modules and propagated native dependencies.
        bool late_loaded = false;
        for (const auto& entry : map) {
            if (required_mods.find(entry.first) == required_mods.end()) {
                late_loaded = true;
                break;
            }
        }
        if (late_loaded) {
            rebuild_graph();
            continue;
        }
        // the modules that the modules deleted (with the originals of a reinjected user module) required have one
        // dependent less
        for (auto ri = required_mods.begin(); ri != required_mods.end();) {
            if (map.find(ri->first.c_str()) != map.end()) {
                ++ri;
                continue;
            }
            for (const std::string& dep : ri->second) {
                auto di = dependents.find(dep);
                if (di != dependents.end()) {
                    --di->second;
                }
            }
            ri = required_mods.erase(ri);
        }
    }

    assert(modset.empty());
    {
        AutoLocker al(mutex);
        teardown_deleting.clear();
        teardown_deleted.clear();
        teardown_reloaded.clear();
    }
}

void QoreModuleManager::issueParseCmd(const QoreProgramLocation* loc, const char* mname, const QoreString& cmd) {
    ExceptionSink xsink;

    QoreProgram* pgm = getProgram();

    // issue #4254: must run module commands unlocked
    QoreAbstractModule* mi;
    {
        QoreModuleLoadDroppedExceptions dropped;
        OptLocker ol(&mutex);
        mi = loadModuleIntern(xsink, xsink, mname, pgm);
    }
    // the error of the load is released after the mutex (see QoreModuleLoadDroppedExceptions)
    if (xsink) {
        parseException(*loc, "PARSE-COMMAND-ERROR", loadModuleError(mname, xsink));
        return;
    }
    if (!mi) {
        parseException(*loc, "PARSE-COMMAND-ERROR", new QoreStringNodeMaker("cannot load builtin feature '%s' as "
            "a module", mname));
        return;
    }
    // the module that the directive loaded, with the options that it gave it, as for a module request: an AOT module
    // compiled from this Program loads it with them, and before its initialization if the directive precedes the
    // header of a module that declares functional domains (qore#6406, qore#6386)
    qore_program_private::get(*pgm)->addParseModuleRestrictions(mi->getName(),
        get_inherited_module_parse_options(pgm->getParseOptions(), PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS
            | PO_ENABLE_DEBUG) & ~QoreParseOptions::POSITIVE_OPTIONS);

    // the code that issues the command is the Program being parsed: it has the parse options in force at the
    // directive and, as a parse can be run by restricted code, the restrictions of the code running the parse.  The
    // source of a library module that is being loaded is judged as module code is everywhere in Qore: by the sandbox
    // that governs it, not by parse options, which here are only what the module's Program inherited from the code
    // that loads it; that code does not issue the commands that the module's source issues.  A module that code
    // which is not trusted chose by a path of its own is not library code: that code issues them (issue #5699)
    QoreParseOptions po;
    if (!get_module_def_context() || !qore_module_load_is_library()) {
        po = pgm->getParseOptions() | runtime_get_parse_options();
    }
    bool sandboxed = qore_command_issuer_is_sandboxed();
    if (const QoreModuleCommandContext* outer = QoreModuleCommandContext::get()) {
        po |= outer->getParseOptions();
        sandboxed = sandboxed || outer->isSandboxed();
    }
    // an issuer restricted from a class that the module's runtime does not enforce is refused what
    // PO_NO_UNCONTROLLED_APIS refuses (qore#7832)
    // the restriction classes of a sandbox that governs the issuer count as well; a compiled program records them
    // with the options of the directive, so that its replay recomputes the augmentation (decision D4)
    const int64 sandbox_classes = qore_command_sandbox_classes();
    QoreModuleCommandContext ctx(QoreModuleCommandContext::MC_PARSE, pgm, pgm,
        qore_augment_uncontrolled_api_restrictions(po, mi->getEnforcedDomains(), sandbox_classes), sandboxed,
        sandbox_classes);
    QoreModuleCommandScope scope(ctx);
    mi->issueModuleCmd(loc, cmd, qore_program_ops(pgm).getParseExceptionSink());
    // a compiled program replays the command with the restrictions that were in force at the directive, before the
    // augmentation, which the replay recomputes for the module that it loads then (qore#7832)
    // (a sandbox that refuses uncontrolled APIs is recorded as PO_NO_UNCONTROLLED_APIS, so that the replay refuses
    // them whatever the sandbox of the code that loads the compiled program then)
    QoreParseOptions recorded_po = po | QoreParseOptions(sandbox_classes);
    if (sandboxed && !qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)) {
        recorded_po |= QoreParseOptions(PO_NO_UNCONTROLLED_APIS);
    }
    qore_program_private::get(*pgm)->addModuleParseCommand(mname, cmd,
        recorded_po & QoreModuleCommandRestrictions::getRestrictingOptions());
}

#define QORE_MAX_MODULE_ERROR_DESC 200
int QoreModuleManager::issueRuntimeCmd(const char* mname, QoreProgram* pgm, const QoreString& cmd,
        ExceptionSink* xsink, QoreModuleCommandContext::Origin origin, const QoreParseOptions* declared_po) {
    // a replayed directive is always issued to the Program whose directive it is
    assert(origin != QoreModuleCommandContext::MC_REPLAY || pgm);
    // the restrictions of the code that issues the command, taken before the thread switches to the Program that
    // the command applies to: in the handler, getProgram() is that Program (issue #5699)
    const QoreProgram* issuer = getProgram();
    QoreParseOptions cmd_po;
    bool cmd_sandboxed;
    qore_get_command_restrictions(cmd_po, cmd_sandboxed, declared_po,
        origin == QoreModuleCommandContext::MC_REPLAY);
    // the restriction classes of a sandbox that governs the issuer (for a replay: the code that loads the compiled
    // program; the classes of the sandbox of the directive are in the recorded options), qore#7832
    const int64 cmd_sandbox_classes = qore_command_sandbox_classes();

    // a sandboxed caller stays the caller of the load and of the command, which runs in the target Program below; a
    // module that it chose by path is checked and governed as one that it loads itself (issue #5659)
    QoreCallerSandboxHelper caller_sandbox(pgm, xsink);
    if (*xsink) {
        return -1;
    }

    // a command issued to another Program runs there, and the module decides what it allows by that Program's
    // parse options and sandbox: code that is not trusted would get what its own Program does not allow, such as a
    // Python interpreter with native file access (issue #5659).  It may issue a command to another Program only if its
    // own Program is not sandboxed and the target has every restriction that its code has.
    // A replayed command is not one: it is a %module-cmd directive of the source of the target Program itself, which
    // the compiled program recorded, replayed into that Program when it is loaded (the code that loads a compiled
    // module is still running then, so getProgram() is the loader).  Its source issued it to its own Program, as the
    // directive does when the module is loaded from its source, and it is judged as that directive is (see
    // qore_get_command_restrictions())
    if (pgm && pgm != getProgram() && origin != QoreModuleCommandContext::MC_REPLAY) {
        const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
            & ~QoreParseOptions(QDOM_IN_MODULE);
        // restricted code, also through the code of a trusted (governed) sandbox that acts for it (a thread, task or
        // callback started or created for it); the code of a trusted sandbox issues commands as trusted code
        // otherwise (qore#7737); code compiled in another Program than the one it runs in is that Program's code
        // (qore#7202)
        if (qore_calling_code_is_restricted() || qore_caller_is_restricted()) {
            xsink->raiseException("RUNTIME-COMMAND-ERROR", new QoreStringNodeMaker("cannot issue a command for "
                "module '%s' to another Program: sandboxed code can only issue module commands to its own Program",
                mname));
            return -1;
        }
        QoreParseOptions missing = runtime_get_effective_program_parse_options() & restricting
            & ~pgm->getParseOptions();
        if (!!missing) {
            xsink->raiseException("RUNTIME-COMMAND-ERROR", new QoreStringNodeMaker("cannot issue a command for "
                "module '%s' to another Program: the target Program lacks restrictions that the calling code has "
                "(parse options 0x" QLLX ")", mname, missing.getLo()));
            return -1;
        }
    }

    QoreAbstractModule* mi = nullptr;
    // a module that the Program has already loaded is not loaded again: as in runTimeLoadModule(), its parse lock is
    // not needed then, so the command does not wait for a parse of the Program in another thread
    const std::string feature = get_module_feature_name(mname);
    if (pgm && qore_program_private::get(*pgm)->hasCommittedFeature(feature.c_str())) {
        OptLocker ol(&mutex);
        mi = findModuleUnlocked(feature.c_str());
        // a module that a tenant chose is used only as for any lookup of it (see mayUseTenantModule())
        if (mi && mi->isTenantChosen() && !mayUseTenantModule(*mi, pgm)) {
            mi = nullptr;
        }
    }
    if (!mi) {
        // the module is loaded as with Program::loadModule() (see runTimeLoadModule()), with the target Program's
        // parse lock held; the lock is not waited for: a parse of the Program in another thread could be waiting for
        // this thread (two commits that issue module commands to each other's Program, or a parse that waits for a
        // lock that this thread's caller holds, such as the Python GIL), so the command is refused then
        QoreModuleLoadDroppedExceptions dropped;
        QoreModuleLoadLockHelper aot_init_al;
        ProgramRuntimeParseContextHelper pah(xsink, pgm, true);
        if (*xsink) {
            return -1;
        }
        OptLocker ol(&mutex);
        mi = loadModuleIntern(*xsink, *xsink, mname, pgm);
        if (!mi && !*xsink) {
            xsink->raiseException("RUNTIME-COMMAND-ERROR", new QoreStringNodeMaker("cannot load builtin feature '%s' "
                "as a module", mname));
        }
        if (*xsink) {
            return -1;
        }
        assert(mi);
    }

    // the handler runs with the target Program current; the switch keeps the thread's local data consistent with it
    // (qore#6185, qore#6537).  It is not an entry: the command is judged by the caller sandbox above, and a replayed
    // command as the directive of its source
    QoreProgramContextHelper pch(pgm);

    // the handler gets the restrictions of the issuing code, not those of the target Program it runs in (issue #5699),
    // with PO_NO_UNCONTROLLED_APIS if they restrict a class that the module's runtime does not enforce (qore#7832)
    QoreModuleCommandContext cmd_ctx(origin, issuer, pgm,
        qore_augment_uncontrolled_api_restrictions(cmd_po, mi->getEnforcedDomains(), cmd_sandbox_classes),
        cmd_sandboxed, cmd_sandbox_classes);
    QoreModuleCommandScope cmd_scope(cmd_ctx);

    // issue #4254: module commands run unlocked
    mi->issueModuleCmd(&loc_builtin, cmd, xsink);
    // enrich exception description if present
    if (*xsink) {
        appendModuleCmdErrorDesc(*xsink, cmd);
    }
    return *xsink ? -1 : 0;
}

void QoreModuleManager::appendModuleCmdErrorDesc(ExceptionSink& xsink, const QoreString& cmd) {
    // the command is appended as text, converted to the encoding of the description (qore#6741): it is taken in UTF-8,
    // which every encoding converts to, up to its first end of line and at most QORE_MAX_MODULE_ERROR_DESC characters,
    // so that it is never cut inside a character
    ExceptionSink cmd_xsink;
    TempEncodingHelper ucmd(cmd, QCS_UTF8, &cmd_xsink);
    if (!ucmd) {
        // a command that is not valid in its encoding is not appended
        cmd_xsink.clear();
        return;
    }
    qore_offset_t i = ucmd->find('\n');
    if (i == -1) {
        i = ucmd->find('\r');
    }
    QoreString text(": module command error from command '", QCS_UTF8);
    if (i == 0) {
        text.concat(ucmd->c_str(), ucmd->size());
        text.concat('\'');
    } else {
        bool cut = i > 0;
        QoreString part(ucmd->c_str(), cut ? static_cast<size_t>(i) : ucmd->size(), QCS_UTF8);
        if (part.length() > QORE_MAX_MODULE_ERROR_DESC) {
            std::unique_ptr<QoreString> prefix(part.substr(0, QORE_MAX_MODULE_ERROR_DESC, &cmd_xsink));
            if (!prefix) {
                cmd_xsink.clear();
                return;
            }
            part.set(*prefix);
            cut = true;
        }
        if (cut) {
            part.trim();
        }
        text.concat(part.c_str(), part.size());
        text.concat(cut ? "...'" : "'");
    }
    qore_exception_sink_ops(xsink).appendLastDescription(text);
}

int ModuleManager::issueRuntimeCmd(const char* mname, QoreProgram* pgm, const QoreString& cmd,
        ExceptionSink* xsink) {
    return QMM.issueRuntimeCmd(mname, pgm, cmd, xsink);
}

QoreProgram* ModuleManager::findUserModuleProgram(const char* name) {
    QoreAbstractModule* m = QMM.findModule(name);
    if (!m || !m->isUser()) {
        return nullptr;
    }
    return static_cast<QoreUserModule*>(m)->getProgram();
}

int ModuleManager::setModuleParseOptionMask(const QoreParseOptions& strip, const QoreParseOptions& add,
        ExceptionSink* xsink) {
    return QMM.setParseOptionMask(QoreModuleParseOptionMask{strip, add}, xsink);
}

QoreParseOptions ModuleManager::getMaskableParseOptions() {
    return QoreModuleParseOptionMask::maskable();
}

void ModuleManager::getModuleParseOptionMask(QoreParseOptions& strip, QoreParseOptions& add) {
    QoreModuleParseOptionMask mask = QMM.getParseOptionMask();
    strip = mask.strip;
    add = mask.add;
}

int ModuleManager::runTimeLoadModuleMasked(ExceptionSink* xsink, const char* name, QoreProgram* pgm,
        const QoreParseOptions& strip, const QoreParseOptions& add) {
    return QMM.runTimeLoadModuleMasked(*xsink, *xsink, name, pgm ? pgm : getProgram(),
        QoreModuleParseOptionMask{strip, add});
}

int ModuleManager::addModuleParseOptionMask(const char* name, const QoreParseOptions& strip,
        const QoreParseOptions& add, ExceptionSink* xsink) {
    return QMM.addModuleParseOptionMask(name, QoreModuleParseOptionMask{strip, add}, xsink);
}

int ModuleManager::getModuleParseOptionMask(const char* name, QoreParseOptions& strip, QoreParseOptions& add,
        ExceptionSink* xsink) {
    QoreAbstractModule* mi = QMM.findModule(name);
    if (!mi) {
        xsink->raiseException("MODULE-PARSE-OPTION-MASK-ERROR", "module '%s' is not loaded", name);
        return -1;
    }
    QoreModuleParseOptionMask mask = mi->getParseOptionMask();
    strip = mask.strip;
    add = mask.add;
    return 0;
}

QoreHashNode* ModuleManager::getModuleHash() {
   return QMM.getModuleHash();
}

//! Returns the entry of a module in the listings
/** @param limited if true, the entry does not say how the module was first loaded, nor with which error the load of a
    child module failed, as other code can have loaded it (qore#9004)
*/
static QoreHashNode* module_listing_entry(const QoreAbstractModule& mi, bool with_filename, bool limited) {
    ReferenceHolder<QoreHashNode> h(mi.getHash(with_filename), nullptr);
    if (limited) {
        h->removeKey("injected", nullptr);
        h->removeKey("reinjected", nullptr);
        // the hashes were made for this entry: each has one reference
        QoreValue children = h->getKeyValue("child-modules");
        if (children.getType() == NT_HASH) {
            HashIterator i(children.get<QoreHashNode>());
            while (i.next()) {
                QoreHashNode* child = i.get().get<QoreHashNode>();
                assert(child->is_unique());
                child->removeKey("err", nullptr);
                child->removeKey("desc", nullptr);
            }
        }
    }
    return h.release();
}

//! Returns the sandboxed Program whose code runs in \a pgm, or nullptr if the code is not that of one (qore#9004)
/** Code compiled in another Program than the one that it runs in is that Program's code (qore#7202).  Qore code enters
    the Program that compiled it, so only the library's own calls run code that way: tested with
    dbg_foreign_code_module_listed()
*/
static const QoreProgram* module_listing_program(const QoreProgram* pgm) {
    const QoreProgram* code_pgm = qore_foreign_calling_code_program();
    if (qore_program_is_sandboxed(code_pgm)) {
        return code_pgm;
    }
    return qore_program_is_sandboxed(pgm) ? pgm : nullptr;
}

//! Sets \a features to the features of \a pgm if its code may see only the modules that it has itself (qore#9004)
/** Read before the lock of the module manager is taken

    @return true if \a pgm is sandboxed; false if the code of \a pgm sees every module that is not private
*/
static bool module_listing_limited(const QoreProgram* pgm, strset_t& features) {
    pgm = module_listing_program(pgm);
    if (!pgm) {
        return false;
    }
    qore_program_private::get(*const_cast<QoreProgram*>(pgm))->getFeatures(features);
    return true;
}

bool QoreModuleManager::isListed(const QoreProgram* pgm, const char* name) {
    pgm = module_listing_program(pgm);
    return !pgm || qore_program_private::get(*const_cast<QoreProgram*>(pgm))->hasFeature(name);
}

QoreHashNode* QoreModuleManager::getModuleHash(QoreProgram* pgm) {
    strset_t features;
    const bool limited = module_listing_limited(pgm, features);
    // the paths of the modules are external information, also for the code of a host Program called for a borrower
    // restricted from it (qore#7693)
    bool with_filename = !(runtime_get_parse_options() & PO_NO_EXTERNAL_INFO) && !runtime_no_external_info();
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoHashTypeInfo), nullptr);
    qore_hash_private* ph = qore_hash_private::get(**h);
    AutoLocker al(mutex);
    for (module_map_t::const_iterator i = map.begin(); i != map.end(); ++i) {
        if (!i->second->isPrivate() && (!limited || features.count(i->second->getName()))) {
            ph->setKeyValueIntern(i->second->getName(), module_listing_entry(*i->second, with_filename, limited));
        }
    }
    return h.release();
}

QoreListNode* ModuleManager::getModuleList() {
   return QMM.getModuleList();
}

QoreListNode* QoreModuleManager::getModuleList(QoreProgram* pgm) {
    strset_t features;
    const bool limited = module_listing_limited(pgm, features);
    // the paths of the modules are external information, also for the code of a host Program called for a borrower
    // restricted from it (qore#7693)
    bool with_filename = !(runtime_get_parse_options() & PO_NO_EXTERNAL_INFO) && !runtime_no_external_info();
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoHashTypeInfo), nullptr);
    AutoLocker al(mutex);
    for (module_map_t::const_iterator i = map.begin(); i != map.end(); ++i) {
        if (!i->second->isPrivate() && (!limited || features.count(i->second->getName()))) {
            l->push(module_listing_entry(*i->second, with_filename, limited), nullptr);
        }
    }
    return l.release();
}

char version_list_t::set(const char* v) {
    ver = v;

    // set version list
    ver.trim();

    char* a;
    char* p = a = (char*)ver.c_str();
    while (*p) {
        if (*p == '.') {
            char save = *p;
            *p = '\0';
            push_back(atoi(a));
            //printd(5, "this=%p a=%s\n", this, a);
            *p = save;
            a = p + 1;
        } else if (!qore_isdigit(*p))
            return *p;
        ++p;
    }
    //printd(5, "this=%p a=%s FINAL\n", this, a);
    push_back(atoi(a));
    return '\0';
}

bool QoreModuleManager::checkModuleLoadCycle(const char* feature, int owner_tid, const void* key,
        ExceptionSink& xsink) {
    // the wait for the owner is recorded in the wait-for graph that the waits for lazy shared values share, unless
    // it would close a cycle of waits, of module loads or of builds of lazy shared values (qore#8919): parking would
    // deadlock then.  Called with mutex held; the graph's lock is a leaf lock
    int me = q_gettid();
    std::vector<QoreWaitGraphHop> chain;
    try {
        // the key of the wait (a load entry, which stays in the map while this thread is counted as its waiter, or
        // the module whose children are being attached) ends it when the load or the attach ends
        if (!qore_wait_graph_add_thread_wait(me, owner_tid, key, &chain)) {
            return false;
        }
    } catch (std::bad_alloc&) {
        xsink.outOfMemory();
        return true;
    }
    // sandboxed code is not told which modules other threads load (qore#9004)
    if (module_msg_hides_other_loads(nullptr)) {
        for (const QoreWaitGraphHop& hop : chain) {
            if (hop.value_wait) {
                xsink.raiseException("SHARED-INIT-CYCLE", "feature '%s' cannot be waited for: its load waits for the "
                    "build of a lazy shared value that waits for this thread", feature);
                return true;
            }
        }
        xsink.raiseException("CIRCULAR-MODULE-DEPENDENCY", "circular module dependency detected while loading feature "
            "'%s'", feature);
        return true;
    }
    // format a readable chain, annotating each thread with the feature it is initializing (not with one whose
    // load it finished, whose entry is kept for its waiters)
    std::map<int, const std::string*> features_by_owner;
    size_t cancel_check = 0;
    for (const auto& entry : module_load_map) {
        if (++cancel_check % 100 == 0
                && qore_check_cancel(&xsink, "module dependency cycle report")) {
            return true;
        }
        if (entry.second.state == MLS_INITIALIZING) {
            features_by_owner.emplace(entry.second.owner_tid, &entry.first);
        }
    }
    // a cycle that also passes through a wait for the build of a lazy shared value is not a circular dependency of
    // the modules: whether a wait for a module load or one for a value closes it depends on the order of the
    // threads, and another order avoids it.  It gets the error of the value waits, which a caller tells from the
    // errors that repeat on every call (qore#7712), whichever wait closes it (qore#8919); a cycle of module loads
    // only is a circular dependency, which repeats
    bool mixed = false;
    for (const QoreWaitGraphHop& hop : chain) {
        if (hop.value_wait) {
            mixed = true;
            break;
        }
    }
    SimpleRefHolder<QoreStringNode> desc(mixed
        ? new QoreStringNodeMaker("feature '%s' cannot be waited for: its load waits, directly or through other "
            "threads, for the build of a lazy shared value that waits for this thread: ", feature)
        : new QoreStringNodeMaker("circular module dependency detected while loading feature '%s': ", feature));
    cancel_check = 0;
    for (size_t j = 0; j < chain.size(); ++j) {
        if (++cancel_check % 100 == 0
                && qore_check_cancel(&xsink, "module dependency cycle report")) {
            return true;
        }
        if (j) {
            // a thread that waits for the build of a lazy shared value (qore#8919)
            desc->concat(chain[j - 1].value_wait ? " -> (lazy shared value built by) " : " -> ");
        }
        int tid = chain[j].tid;
        auto fi = features_by_owner.find(tid);
        if (fi != features_by_owner.end()) {
            desc->sprintf("'%s' (tid %d)", fi->second->c_str(), tid);
        } else {
            desc->sprintf("tid %d", tid);
        }
    }
    xsink.raiseException(mixed ? "SHARED-INIT-CYCLE" : "CIRCULAR-MODULE-DEPENDENCY", desc.release());
    return true;
}

void QoreModuleManager::clearModuleLoadWaitEdge(int tid) {
    qore_wait_graph_remove(tid);
}

void QoreModuleManager::endModuleLoadWaits(const ModuleLoadEntry& e) {
    // the waiters wait for no thread until they run again (qore#8919): the thread that ran the load can wait for a
    // value that one of them builds before it runs
    if (e.waiters) {
        qore_wait_graph_end_thread_waits(&e);
    }
}

ModuleLoadMapHelper::ModuleLoadMapHelper(const char* feature, ExceptionSink& xsink, bool unlock_now)
        : xsink(xsink), unlocked(false) {
    // Only a lingering terminal (LOADED/FAILED) entry, kept alive for waiters to observe, may still be
    // present for this feature; an in-progress reservation on another thread must never reach here
    // (the waiter loop in loadModuleIntern guarantees the feature is absent before we get here).  Such
    // an entry is always this thread's own leftover from an earlier phase of the same load (e.g. the
    // parse-phase reservation handing off to this init-phase reservation for the same feature).
    //
    // Re-open that same entry in place rather than erasing and re-inserting it.  A cross-thread waiter
    // may be parked on it with its wait recorded in the entry's waiters count; erasing would silently
    // discard that count, and a fresh entry that (as here) reuses this thread's TID as owner_tid would
    // then fail the waiter's assert(waiters) on wake-up — it re-finds an owner-matching entry whose
    // waiters count has been reset to 0.  Preserving waiters keeps the parse->init handoff a single
    // continuous single-writer reservation as far as waiter accounting is concerned.
    QoreModuleManager::module_load_map_t::iterator ex = QMM.module_load_map.find(feature);
    if (ex != QMM.module_load_map.end()) {
        assert(ex->second.state != QoreModuleManager::MLS_INITIALIZING);
        // reset the entry to a fresh reservation owned by this thread, preserving its waiters count
        ex->second.owner_tid = q_gettid();
        ex->second.state = QoreModuleManager::MLS_INITIALIZING;
        ex->second.err.clear();
        ex->second.desc.clear();
        ex->second.err_sandboxed = false;
        ex->second.err_pgm_id = 0;
        ex->second.err_host_origin = false;
        i = ex;
    } else {
        i = QMM.module_load_map.insert(QoreModuleManager::module_load_map_t::value_type(
            feature, QoreModuleManager::ModuleLoadEntry(q_gettid()))).first;
    }
    // recorded again for each phase of the load; 0 while the caller is hidden from the initialization of library code,
    // whose error other threads are then not told
    i->second.loader_pgm_id = qore_module_load_requester_id();

    // increment nested load depth counter
    ++module_load_depth;

    if (unlock_now) {
        unlock();
    }
}

void ModuleLoadMapHelper::unlock() {
    if (!unlocked) {
        // Run initialization unlocked.
        QMM.mutex.unlock();
        unlocked = true;
    }
}

void ModuleLoadMapHelper::lock() {
    if (unlocked) {
        QMM.mutex.lock();
        unlocked = false;
    }
}

ModuleLoadMapHelper::~ModuleLoadMapHelper() {
    // decrement nested load depth counter
    --module_load_depth;

    if (unlocked) {
        QMM.mutex.lock();
    }

    // record the terminal state so waiters observe success/failure instead of racing the module map.
    // Every failure path sets xsink before the reservation is released, so a pending exception means
    // this load failed; a clean xsink means it succeeded.
    if (xsink) {
        i->second.state = QoreModuleManager::MLS_FAILED;
        // note: these values can be held in inline short string storage, which has no
        // QoreStringNode, so the data helper must be used to read the bytes
        QoreStringDataHelper err(xsink.getExceptionErr());
        if (err) {
            i->second.err = err.c_str();
        }
        QoreStringDataHelper edesc(xsink.getExceptionDesc());
        if (edesc) {
            i->second.desc = edesc.c_str();
        }
        i->second.err_sandboxed = qore_exception_sandboxed_origin(xsink, i->second.err_pgm_id);
        i->second.err_host_origin = qore_exception_host_origin(xsink);
    } else {
        i->second.state = QoreModuleManager::MLS_LOADED;
    }
    QMM.endModuleLoadWaits(i->second);

    // wake any waiters so they can observe the terminal state
    if (QMM.module_load_waiting) {
        QMM.module_load_cond.broadcast();
    }

    // if no cross-thread waiter is parked on this entry, GC it now (fast path, as before); otherwise
    // leave it for the last waiter to erase after it has read the terminal state
    if (i->second.waiters == 0) {
        QMM.module_load_map.erase(i);
    }
}

#ifdef DEBUG
bool QoreModuleManager::dbgHoldLoad(const char* name) {
    AutoLocker al(mutex);
    if (module_load_map.find(name) != module_load_map.end()) {
        return false;
    }
    module_load_map.insert(module_load_map_t::value_type(name, ModuleLoadEntry(q_gettid())));
    return true;
}

bool QoreModuleManager::dbgReleaseLoad(const char* name) {
    AutoLocker al(mutex);
    module_load_map_t::iterator i = module_load_map.find(name);
    if (i == module_load_map.end() || i->second.state != MLS_INITIALIZING) {
        return false;
    }
    i->second.state = MLS_LOADED;
    endModuleLoadWaits(i->second);
    if (module_load_waiting) {
        module_load_cond.broadcast();
    }
    if (!i->second.waiters) {
        module_load_map.erase(i);
    }
    return true;
}

bool QoreModuleManager::dbgWaitLoadWaiters(const char* name, unsigned count, int timeout_ms) {
    AutoLocker al(mutex);
    while (true) {
        module_load_map_t::iterator i = module_load_map.find(name);
        if (i != module_load_map.end() && i->second.waiters >= count) {
            return true;
        }
        if (dbg_load_waiter_cond.wait(mutex, timeout_ms)) {
            return false;
        }
    }
}
#endif
