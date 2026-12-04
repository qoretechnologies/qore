/*
    qore-main.cpp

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

#include <qore/DBI.h>
#include <qore/QoreHttpClientObject.h>

#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreSandboxLimits.h"
#include "qore/intern/QoreSignal.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/EncryptionTransforms.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QuicSessionTicketCache.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/qore_stdio.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/conf.h>
#include <openssl/provider.h>

#if defined(DARWIN)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <dlfcn.h>
#include <link.h>
#elif !defined(_Q_WINDOWS)
#include <dlfcn.h>
#endif
#include <climits>

// initialized flag
std::atomic<bool> qore_initialized = {false};

// shutdown flag
std::atomic<bool> qore_shutdown = {false};
std::atomic<bool> qore_thread_start_closed = {false};
std::atomic<bool> qore_foreign_threads_in_module_code = {false};
std::atomic<bool> qore_types_deleted = {false};

// exiting flag
std::atomic<bool> qore_exiting = {false};

#ifdef DARWIN
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char** environ;
#endif

int qore_trace = 0;
int debug = 0;
int qore_library_options = QLO_NONE;
std::atomic<int> qore_global_http2_mode{1};  // HTTP2_MODE_AUTO by default

// issue #3818: qore SSL app-specific data index
int qore_ssl_data_index = -1;

qore_license_t qore_license;

const QoreStringMaker mpfrInfo("runtime: %s built with: %s (%d.%d.%d)", mpfr_get_version(), MPFR_VERSION_STRING,
    MPFR_VERSION_MAJOR, MPFR_VERSION_MINOR, MPFR_VERSION_PATCHLEVEL);

OSSL_PROVIDER* ssl_prov_legacy = nullptr,
    * ssl_prov_default = nullptr;

#if !defined(_Q_WINDOWS) && defined(QORE_INSTALL_LIBDIR) && defined(QORE_INSTALL_MODULE_DIR) \
    && defined(QORE_INSTALL_MODULE_VER_DIR) && defined(QORE_INSTALL_USER_MODULE_DIR) \
    && defined(QORE_INSTALL_USER_MODULE_VER_DIR)
namespace {

static std::string qore_find_loaded_libqore_path() {
#ifdef __linux__
    struct LibqoreSearch {
        uintptr_t addr;
        std::string path;
    };
    LibqoreSearch search{reinterpret_cast<uintptr_t>(&qore_find_loaded_libqore_path), {}};
    auto cb = [](struct dl_phdr_info* info, size_t, void* data) -> int {
        auto* s = static_cast<LibqoreSearch*>(data);
        if (!info || !info->dlpi_name || !info->dlpi_name[0]) {
            return 0;
        }
        for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
            if (info->dlpi_phdr[i].p_type != PT_LOAD) {
                continue;
            }
            uintptr_t start = static_cast<uintptr_t>(info->dlpi_addr) + info->dlpi_phdr[i].p_vaddr;
            uintptr_t end = start + info->dlpi_phdr[i].p_memsz;
            if (s->addr >= start && s->addr < end) {
                s->path = info->dlpi_name;
                return 1;
            }
        }
        return 0;
    };
    dl_iterate_phdr(cb, &search);
    if (!search.path.empty()) {
        return search.path;
    }
#endif
    Dl_info info;
    if (dladdr(reinterpret_cast<const void*>(&qore_find_loaded_libqore_path), &info)
            && info.dli_fname && info.dli_fname[0]) {
        return std::string(info.dli_fname);
    }
    return std::string();
}

static bool qore_strip_rel_libdir(const std::string& lib_file, const std::string& rel_libdir,
        std::string& out_prefix) {
    size_t sep = lib_file.rfind('/');
    if (sep == std::string::npos || sep == 0) {
        return false;
    }
    std::string lib_dir = lib_file.substr(0, sep);
    while (lib_dir.size() > 1 && lib_dir.back() == '/') {
        lib_dir.pop_back();
    }
    // Never treat a CMake build tree as a relocated installation
    if (access((lib_dir + "/CMakeCache.txt").c_str(), F_OK) == 0) {
        return false;
    }
    std::string suffix = "/";
    suffix += rel_libdir;
    if (lib_dir.size() < suffix.size()
            || lib_dir.compare(lib_dir.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }
    out_prefix = lib_dir.substr(0, lib_dir.size() - suffix.size());
    return true;
}

//! Resolves prefix-relative module directories from the loaded libqore image when relocated on Unix (qore#8434).
struct QoreRelocatedInstallDirs {
    std::string module_dir;
    std::string module_ver_dir;
    std::string user_module_dir;
    std::string user_module_ver_dir;
    std::string install_prefix;

    QoreRelocatedInstallDirs() {
        std::string rel_libdir(QORE_INSTALL_LIBDIR);
        while (!rel_libdir.empty() && rel_libdir.back() == '/') {
            rel_libdir.pop_back();
        }
        // If libdir was configured outside CMAKE_INSTALL_PREFIX (absolute), keep compiled-in paths
        if (rel_libdir.empty() || rel_libdir[0] == '/') {
            return;
        }

        std::string raw_path = qore_find_loaded_libqore_path();
        if (raw_path.empty()) {
            return;
        }

        std::string runtime_prefix;
        bool resolved = false;
        char canon[PATH_MAX];
        if (realpath(raw_path.c_str(), canon)) {
            resolved = qore_strip_rel_libdir(std::string(canon), rel_libdir, runtime_prefix);
        }
        // Fall back to the pre-realpath path for symlinked libdirs (e.g. lib64 -> lib)
        if (!resolved && raw_path[0] == '/') {
            resolved = qore_strip_rel_libdir(raw_path, rel_libdir, runtime_prefix);
        }
        if (!resolved) {
            return;
        }

        auto apply_rel = [&](std::string& storage, const char*& target, const char* rel) {
            if (rel && rel[0] != '\0' && rel[0] != '/') {
                storage = runtime_prefix;
                storage.push_back('/');
                storage.append(rel);
                target = storage.c_str();
            }
        };

        apply_rel(module_dir, qore_module_dir, QORE_INSTALL_MODULE_DIR);
        apply_rel(module_ver_dir, qore_module_ver_dir, QORE_INSTALL_MODULE_VER_DIR);
        apply_rel(user_module_dir, qore_user_module_dir, QORE_INSTALL_USER_MODULE_DIR);
        apply_rel(user_module_ver_dir, qore_user_module_ver_dir, QORE_INSTALL_USER_MODULE_VER_DIR);

        install_prefix = runtime_prefix.empty() ? std::string("/") : runtime_prefix;
        qore_install_prefix = install_prefix.c_str();
    }
};

static const QoreRelocatedInstallDirs qore_relocated_install_dirs;

} // namespace
#endif

#if defined(DARWIN) || defined(__linux__)
static bool qore_is_libqore_basename(const char* path) {
    if (!path || !*path) {
        return false;
    }
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return !strncmp(base, "libqore.", 8) || !strncmp(base, "libqore.so", 10);
}

static std::string qore_canonicalize_path(const char* path) {
    if (!path || !*path) {
        return std::string();
    }
    char resolved[PATH_MAX];
    if (realpath(path, resolved)) {
        return std::string(resolved);
    }
    return std::string(path);
}

//! Returns true if more than one libqore is loaded
/** @param self_path set to the canonical path of this libqore, which the module manager uses (see
    QoreModuleManager::init()): dladdr() is costly with glibc, which reads every dynamic symbol of the library
*/
static bool qore_check_duplicate_libqore(std::string& self_path) {
    std::set<std::string> paths;

    Dl_info info;
    if (dladdr((void*)&qore_check_duplicate_libqore, &info) && info.dli_fname) {
        self_path = qore_canonicalize_path(info.dli_fname);
        if (!self_path.empty()) {
            paths.insert(self_path);
        }
    }

#if defined(DARWIN)
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; ++i) {
        const char* name = _dyld_get_image_name(i);
        if (!qore_is_libqore_basename(name)) {
            continue;
        }
        std::string p = qore_canonicalize_path(name);
        if (!p.empty()) {
            paths.insert(p);
        }
    }
#elif defined(__linux__)
    auto callback = [](struct dl_phdr_info* info, size_t, void* data) -> int {
        auto* setp = static_cast<std::set<std::string>*>(data);
        if (!info || !info->dlpi_name || !info->dlpi_name[0]) {
            return 0;
        }
        if (!qore_is_libqore_basename(info->dlpi_name)) {
            return 0;
        }
        std::string p = qore_canonicalize_path(info->dlpi_name);
        if (!p.empty()) {
            setp->insert(p);
        }
        return 0;
    };
    dl_iterate_phdr(callback, &paths);
#endif

    if (paths.size() <= 1) {
        return false;
    }

    fprintf(stderr, "qore_init(): multiple libqore images loaded; exiting to avoid crashes:\n");
    for (const auto& p : paths) {
        fprintf(stderr, "  %s\n", p.c_str());
    }
    fflush(stderr);
    return true;
}
#endif

void qore_init(qore_license_t license, const char* def_charset, bool show_module_errors, int n_qore_library_options) {
    qore_ensure_standard_fds();
    // an allocation failure that no code can handle is reported before the process ends (qore#7466)
    qore_install_terminate_handler();

    qore_license = license;
    qore_library_options = n_qore_library_options;
    // a value that is not valid is reported now, at the start of the process (qore#7027)
    qore_init_module_cleanup_timeout();
    qore_init_module_cleanup_handover_grace();

    // the canonical path of this libqore, for the module manager
    std::string libqore_path;
#if defined(DARWIN) || defined(__linux__)
    static bool duplicate_checked = false;
    if (!duplicate_checked) {
        duplicate_checked = true;
        if (qore_check_duplicate_libqore(libqore_path)) {
            _exit(1);
        }
    }
#endif

    // initialize openssl library
    if (!qore_check_option(QLO_DISABLE_OPENSSL_INIT)) {
        // Process the OpenSSL configuration file here, on the main thread, before any user code can
        // create a TLS context.
        //
        // OpenSSL does this lazily otherwise, inside the first call that needs it, and remembers
        // the result for the life of the process.  A configuration file that this OpenSSL build
        // cannot process and that sets "config_diagnostics = 1" makes that load fail (the usual way
        // to get one is a distribution config read by a differently patched OpenSSL build), and
        // every SSL_CTX_new() call then returns nullptr with an empty error queue: TLS that cannot
        // be used for a reason the process cannot report.  (Up to OpenSSL 3.6.4 only the first
        // call failed, because the calls OpenSSL makes into its own initialization while it loads
        // the file marked the load as done; 3.6.5 stopped doing that.)
        //
        // So Qore loads the file itself: automatic loading is switched off, which is the only way
        // to keep a failure from being remembered, and the file is then processed with the flags
        // OpenSSL uses.  A file that cannot be processed is reported once, with the reason, and
        // TLS contexts can still be created on any thread.
        //
        // This is only possible when nothing else in the process has used OpenSSL yet; otherwise
        // the file may already have been loaded, and processing it a second time would repeat every
        // module's initialization under whatever is using the library.
        // CRYPTO_set_mem_functions() succeeds only as long as OpenSSL has not allocated any memory,
        // which makes it the test for that; with no functions given it changes nothing.
        bool owns_openssl_config = CRYPTO_set_mem_functions(nullptr, nullptr, nullptr)
            && OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);
        if (!owns_openssl_config) {
            OPENSSL_init_crypto(0, 0);
        }
        SSL_load_error_strings();
        OpenSSL_add_all_algorithms();
        SSL_library_init();
        ERR_load_crypto_strings();

        bool openssl_config_failed;
        if (owns_openssl_config) {
            // the flags OpenSSL uses for its automatic load; "config_diagnostics = 1" in the file
            // overrides the ones that suppress errors
            openssl_config_failed = CONF_modules_load_file(nullptr, nullptr, CONF_MFLAGS_DEFAULT_SECTION
                | CONF_MFLAGS_IGNORE_MISSING_FILE | CONF_MFLAGS_IGNORE_RETURN_CODES) <= 0;
        } else {
            // OpenSSL was in use before Qore was initialized, so the automatic load is all there is.
            // Up to OpenSSL 3.6.4 the call reports success even when the configuration file could
            // not be processed, leaving the reason on the error queue, so both have to be checked.
            openssl_config_failed = !OPENSSL_init_ssl(OPENSSL_INIT_LOAD_CONFIG | OPENSSL_INIT_LOAD_SSL_STRINGS
                | OPENSSL_INIT_LOAD_CRYPTO_STRINGS, nullptr) || ERR_peek_error();
        }
        if (openssl_config_failed) {
            // Drain the queue as well as report it: entries left here belong to no operation, and
            // the next OpenSSL call that inspects the queue would otherwise report them as its own
            // failure.
            fprintf(stderr, "warning: the OpenSSL configuration file could not be processed; the system TLS "
                "configuration has not been applied:\n");
            unsigned long e;
            while ((e = ERR_get_error())) {
                char buf[256];
                ERR_error_string_n(e, buf, sizeof(buf));
                fprintf(stderr, "warning:   %s\n", buf);
            }
            fflush(stderr);
        }
    }

    // Load the default and legacy providers.  A provider that cannot be loaded is a condition of the
    // environment, not a programming error (qore#8222): the legacy provider is a module that OpenSSL
    // loads from its modules directory, which an OpenSSL built with "no-legacy" does not have and
    // which distributions may package separately.  Qore then runs without it, and the algorithms
    // that only it implements raise their errors where they are used.  The default provider is
    // built into libcrypto, so its load fails only when OpenSSL itself cannot work (ex: no memory);
    // Qore then continues as well, and the algorithms fail where they are used.
    //
    // A failed load leaves its reason on this thread's error queue, where the next OpenSSL call that
    // reads the queue would report it as its own failure, so the errors of the loads are removed.
    ERR_set_mark();
    ssl_prov_default = OSSL_PROVIDER_load(nullptr, "default");
    ssl_prov_legacy = OSSL_PROVIDER_load(nullptr, "legacy");
    ERR_pop_to_mark();

    qore_ssl_data_index = SSL_get_ex_new_index(0, (void*)"qore data index", NULL, NULL, NULL);

    if (qore_library_options & QLO_DISABLE_GARBAGE_COLLECTION) {
        q_disable_gc = true;
    }

    qore_string_init();
    qore_http_client_object_ops::static_init();

    // initialize random number generator
    if (!(qore_library_options & QLO_DO_NOT_SEED_RNG)) {
        unsigned seed = (unsigned)q_clock_getmicros();
#ifdef HAVE_RANDOM
        srandom(seed);
#else
        srand(seed);
#endif
    }

    // initialize thread-local storage
    qore_thread_local_storage_init();

    // init random salt
    qore_init_random_salt();

    // init threading infrastructure
    init_qore_threads();

    // initialize charset encoding support
    qore_encoding_manager_ops(QEM).init(def_charset);
    // ARGV and QORE_ARGV are made before the default encoding is set (qore#7045)
    qore_tag_argv_encoding();

    // init character maps
    init_charmaps();

    init_lib_intern(environ);

    // create default type values
    init_qore_types();

    // the layout of the fields that JIT and AOT code test inline, before any module or code is loaded (qore#7850)
    qore_init_value_layout();

    // init module subsystem
    QMM.init(show_module_errors, libqore_path.empty() ? nullptr : libqore_path.c_str());

#ifdef HAVE_SIGNAL_HANDLING
    // init signals
    QSM.init(qore_library_options & QLO_DISABLE_SIGNAL_HANDLING);
#endif

    // initialize static system namespaces
    staticSystemNamespace = new StaticSystemNamespace;

    // the strings that exception and call-stack hashes share, once the default encoding is set; debug builds check
    // the builtin hashdecls of these hashes, which exist from here on
    qore_exception_strings::init();

    // set up pseudo-methods
    pseudo_classes_init();

    // one-time initializations that a child process created with fork() must not inherit in progress
    qore_network_init_once();

    // create the JIT, which registers its fork handlers
    QoreJIT::init();
    qore_aot_runtime_init_once();

#ifdef _Q_WINDOWS
    // do windows socket initialization
    WORD wsver = MAKEWORD(2, 2);
    WSADATA wsd;
    int err = WSAStartup(wsver, &wsd);
    if (err) {
        printf("qore_init(): WSAStartup() failed with error: %d; sockets will not be available\n", err);
    }
    _set_output_format(_TWO_DIGIT_EXPONENT);
#endif

    // set initialized flag for external modules
    qore_types_deleted.store(false, std::memory_order_relaxed);
    qore_initialized.store(true, std::memory_order_relaxed);
}

//! Set when cleanup leaves the library allocated for a foreign thread, including one found by clearRemainingPrograms().
static std::atomic<bool> cleanup_left_for_foreign_thread{false};

bool qore_cleanup_left_library() {
    return qore_module_cleanup_abandoned() || cleanup_left_for_foreign_thread.load(std::memory_order_acquire);
}

// NOTE: we do not cleanup in reverse initialization order
// the threading subsystem is deleted before the modules are
// unloaded in case there are any module-specific thread
// cleanup functions to be run...
void qore_cleanup() {
    // A background thread finishes its teardown after it has left its Program, with thread_counter.dec() as the last
    // thing it does, so a host that has only destroyed its Programs (qore_destroy_program() waits for the threads
    // running in them) can still have threads finishing here, using what this function frees and, once the process
    // exits, the counter itself; the qore binary waits in ~QoreProgramHelper() already.  Teardown cannot be
    // interrupted, so this is the internal, non-interruptible wait.  The exit hooks, which can stop threads that
    // would otherwise run forever, run first, unless they have run already (see ~QoreProgramHelper())
    qore_run_exit_hooks(nullptr);
    qore_counter_ops(thread_counter).waitForZero();

    // the process-end callbacks of the modules run before anything is torn down (qore#7191)
    qore_run_process_end_callbacks(QPE_CLEANUP);

    // set shutdown flag for external modules
    qore_shutdown.store(true, std::memory_order_relaxed);
    // the declarations retired from now on are freed by the library cleanup (issue #6419)
    qore_type_retirement_shutdown();

    // clean up global async I/O logger before modules and threading are torn down
    qore_async_io_logger_cleanup();

    // purge thread resources before deleting modules
    {
        ExceptionSink xsink;
        purge_thread_resources(&xsink);
    }

    // Stop JIT background compilation before destroying programs/functions: BgCompileWork holds
    // raw pointers to UserVariantBase members.  Keep the LLVM engine alive, however, because user
    // module delete callbacks below can still call functions through published native entry points.
    // A compile still in LLVM is detached rather than awaited here, so that the teardown below goes on
    // while it ends; its thread no longer reads those pointers, and it skips what it can of LLVM.
    // QoreJIT::shutdown() below waits for it and releases the engine, so that no compile is in LLVM when
    // this function returns and the process can return from main() (see
    // QoreJIT::stopBackgroundCompiler(); qore#5842, qore#6296).
    QoreJIT::instance().stopBackgroundCompiler();

    // drop any user-module QoreObject references held by the async I/O
    // controller singleton (logger, timer callback, timer user data) BEFORE
    // user modules are unloaded, so their class data can finish refcounting
    // down and be freed during module cleanup rather than stranded past it.
    // The singleton itself is left alive — actual stop happens below.
    qore_async_io_controller_pre_cleanup();

    // first delete all user modules (runs module del handlers, stops ThreadPools)
    QMM.delUser();

    // the module cleanup stopped waiting for work that it handed over to other threads (qore#7239): those threads can
    // still run in the Programs of the modules and on the workers of the asynchronous I/O controller, so neither is
    // stopped nor torn down; the library is left as it is and its memory is released with the process
    if (qore_module_cleanup_abandoned()) {
        printd(5, "qore_cleanup() leaving the library as it is: the module cleanup stopped waiting for handed-over "
            "work\n");
        // a background compile still in LLVM is waited for, so that no compile is in LLVM when this function returns
        QoreJIT::instance().finishDetachedCompile();
        return;
    }

    // stop the global async I/O controller after modules are done using it;
    // must happen before waitForZero() because the controller's ThreadPool
    // threads (QTF_EXTERNAL_LIFECYCLE) won't exit until the controller stops
    qore_async_io_controller_cleanup();

    // wait for ThreadPool threads (QTF_EXTERNAL_LIFECYCLE) to fully exit after
    // being stopped during module cleanup above and controller cleanup
    // Teardown cannot be interrupted while a native thread may still be using
    // module TLS callbacks. Use the internal, non-interruptible counter wait.
    qore_counter_ops(tp_thread_counter).waitForZero();
    qore_stop_external_thread_reaper();
    // the sandbox watchdog wakes threads through the condition waker, so it is stopped first
    qore_sandbox_watchdog_stop();
    // no thread can be waiting any more
    qore_stop_cond_waker();

#ifdef _Q_WINDOWS
    // do windows socket cleanup
    WSACleanup();
#endif

#ifdef HAVE_SIGNAL_HANDLING
    // stop signal manager
    QSM.del();
#endif

    // no other thread of the library runs Qore code any more (the signal thread has stopped as well); a thread
    // registered with q_register_foreign_thread() can be blocked in Qore code still, and the Programs it runs in are
    // left as they are (see qore_program_private::leaveForeignThreads()).  The Programs of the modules no longer need
    // module lifetime, and the Programs of the user modules, which delUser() deleted, are freed now, before the binary
    // modules are deleted
    // a foreign thread runs module code that nothing will end: the modules and their Programs are left as they are,
    // reachable, until the process ends (see qore_program_private::leaveForeignThreads()); the other Programs are
    // cleared as usual
    // so are they when a Program was left to a foreign thread before (the Program of the script, whose teardown at the
    // end of the process stopped waiting for the foreign threads in it: qore#6904), as its code can use them
    const bool modules_left = qore_foreign_threads_in_module_code.load(std::memory_order_acquire)
        || qore_program_private::hasLeftPrograms();
    if (!modules_left) {
        qore_release_module_program_pins();

        // delete all loadable modules
        QMM.cleanup();
    }

    // the Programs that their owners keep beyond this point (ex: a module's Program with static storage duration,
    // deleted by a static destructor after this function has freed the types) have their data cleared now, while
    // Qore code that their objects run when they are destroyed can still run: the JIT engine, the types and the
    // thread data are released below (qore#6045)
    // no thread can be started by that code: the threads have been waited for and are not waited for again
    qore_thread_start_closed.store(true, std::memory_order_release);
#ifdef DEBUG
    // the value that a test keeps to this point (dbg_keep_until_cleanup(); qore#7540)
    qore_dbg_release_cleanup_holder();
#endif
    qore_program_private::clearRemainingPrograms();

    // a Program that a foreign thread runs in was left as it is (see qore_program_private::leaveForeignThreads()): the
    // thread can be blocked in Qore code for as long as the process lives and uses the library's data (the types, the
    // system namespace, the thread data), so the library is not torn down any further; everything that remains is
    // reachable and is released with the process
    if (modules_left || qore_program_private::hasLeftPrograms()) {
        cleanup_left_for_foreign_thread.store(true, std::memory_order_release);
        printd(5, "qore_cleanup() leaving the library as it is: a Program was left for a foreign thread\n");
        // a background compile still in LLVM is waited for, so that no compile is in LLVM when this function returns
        // (issue #6296); the engine stays, as the foreign thread can still run compiled code
        QoreJIT::instance().finishDetachedCompile();
        return;
    }

    // All module programs and their callable UserVariantBase objects are gone, so native entry
    // points can no longer be reached and the LLVM execution engine may now be released safely.
    QoreJIT::instance().shutdown();

#ifdef HAVE_MPFR_BUILDOPT_TLS_P
    // ensure MPFR caches are released for the main thread
    mpfr_free_cache2(static_cast<mpfr_free_cache_t>(MPFR_FREE_LOCAL_CACHE | MPFR_FREE_GLOBAL_CACHE));
    mpfr_free_pool();
    mpfr_mp_memory_cleanup();
#endif

    // issue #3045: clear module options
    qore_delete_module_options();

    // clear application registry
    qore_delete_app_registry();

    // NOTE: cleanupAllPrograms removed - programs should be cleaned up by module deletion
    // Forcing cleanup here causes crashes due to interdependencies between programs

    // delete thread-local data
    delete_thread_local_data();

    // now free memory (like ARGV, QORE_ARGV, ENV, etc)
    delete_global_variables();

    // delete pseudo-methods
    pseudo_classes_del();

    // delete static system namespace after modules
    delete staticSystemNamespace;
#ifdef DEBUG
    staticSystemNamespace = nullptr;
#endif

    // Module-owned Qore state has been released when the modules were deleted above (see QoreModuleInfo::ns and
    // QoreNamespace::purge()); a module namespace with static storage duration that was not registered still holds
    // its values, which its C++ static destructor releases after the types are freed (or never, if the process ends
    // with _exit()).  Debug builds count them; QORE_TEARDOWN_REPORT names them on stderr.
#ifdef DEBUG
    {
        bool report = q_env_is_set("QORE_TEARDOWN_REPORT");
        unsigned late = qore_count_late_module_namespaces(report);
        if (report) {
            fprintf(stderr, "[TEARDOWN] module namespaces released after qore_cleanup(): %u\n", late);
        }
    }
#endif

    // the declarations and derived types retired and not freed yet, which the library cleanup frees (issue #6419)
    if (q_env_is_set("QORE_DEBUG_TYPE_RETIREMENT")) {
        QoreTypeRetirementInfo info;
        qore_type_retirement_info(info);
        fprintf(stderr, "[TYPE-RETIREMENT] epoch %llu: pending declarations: %zu (freeable: %zu), pending derived types: "
            "%zu (freeable: %zu), oldest pending epoch: %llu, lowest epoch of the threads in Qore code: %llu\n",
            (unsigned long long)info.epoch, info.pending_declarations, info.freeable_declarations,
            info.pending_derived_types, info.freeable_derived_types, (unsigned long long)info.oldest_pending_epoch,
            (unsigned long long)info.min_active_epoch);
    }

    qore_exception_strings::del();

    // delete default type values
    delete_qore_types();
    // Qore values released from here on are released after their types (see qore_ns_private::~qore_ns_private())
    qore_types_deleted.store(true, std::memory_order_release);

    // the declarations of the Programs that were deleted have been freed (see delete_qore_types()), unless a value or
    // a Program held at static scope still references them; debug builds count the others, which were leaked
#ifdef DEBUG
    if (q_env_is_set("QORE_TEARDOWN_REPORT")) {
        fprintf(stderr, "[TEARDOWN] declarations of Programs left after qore_cleanup(): %zu\n",
            qore_count_live_user_type_owners());
    }
#endif

    // delete threading infrastructure
    delete_qore_threads();

    // destroy thread-local storage
    qore_thread_local_storage_destroy();

    // Clear QUIC session ticket cache before OpenSSL cleanup to avoid
    // calling SSL_SESSION_free() on already-freed OpenSSL state
    QuicSessionTicketCache::instance().clear();

    // only perform openssl cleanup if not performed externally
    if (!qore_check_option(QLO_DISABLE_OPENSSL_CLEANUP)) {
        // cleanup openssl library
        ERR_free_strings();

        EVP_cleanup();

        CONF_modules_finish();
        CONF_modules_free();
        CONF_modules_unload(1);

        CRYPTO_cleanup_all_ex_data();

        // refs #4910: free cached cipher and digest references
        crypto_cache_cleanup();

        // Provider unload is best-effort during process teardown. OpenSSL can reject an unload
        // while references owned by third-party modules are still being released; aborting here
        // turns an otherwise successful debug process into a failure without improving cleanup.
        // A provider that could not be loaded at startup (qore#8222) has nothing to unload.
        if (ssl_prov_legacy) {
            OSSL_PROVIDER_unload(ssl_prov_legacy);
            ssl_prov_legacy = nullptr;
        }
        if (ssl_prov_default) {
            OSSL_PROVIDER_unload(ssl_prov_default);
            ssl_prov_default = nullptr;
        }
    }

    printd(5, "qore_cleanup() exiting cleanly\n");
}

extern "C" {
DLLEXPORT int JNI_OnLoad(void* vm, void* reserved) {
    printd(5, "JNI_OnLoad() vm: %p\n", vm);

    // initialize the qore library
    qore_init(QL_MIT);

    // here we pass the VM pointer to the jni module
    qore_set_module_option("jni", "jvm-ptr", reinterpret_cast<int64>(vm));
    ExceptionSink xsink;
    QoreProgramHelper qpgm(0, xsink);
    if (MM.runTimeLoadModule("jni", *qpgm, &xsink)) {
        // output error information to help diagnose module loading failures
        if (xsink.isException()) {
            const QoreValue err = xsink.getExceptionErr();
            const QoreValue desc = xsink.getExceptionDesc();
            std::string err_storage = "unknown error";
            if (err.getType() == NT_STRING) {
                QoreStringValueHelper err_str(err);
                err_storage = err_str->c_str();
            }
            std::string desc_storage = "no description";
            if (desc.getType() == NT_STRING) {
                QoreStringValueHelper desc_str(desc);
                desc_storage = desc_str->c_str();
            }
            fprintf(stderr, "JNI_OnLoad: failed to load jni module: %s: %s\n", err_storage.c_str(),
                desc_storage.c_str());
            fflush(stderr);
        } else {
            fprintf(stderr, "JNI_OnLoad: failed to load jni module (no exception info)\n");
            fflush(stderr);
        }
        return 0;
    }

    // return the JNI version
    ValueHolder rc(qore_get_module_option("jni", "jni-version"), &xsink);
    return static_cast<int>(rc->getAsBigInt());
}
}
