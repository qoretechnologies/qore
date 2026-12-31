/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file forkexit-module.cpp test binary modules whose exit-time code is not safe in a child created with fork()

    Test scaffolding for qore_fork_child_exit_quickly(): this file is built twice, as the modules \c forkexita and
    \c forkexitb, which are built into the build tree but never installed.  Each stands for a module that uses a
    third-party library whose exit-time code is not safe in a child process created with \c fork():
    - \c forkexita registers an \c atexit() handler that blocks forever in a child (as one that joins a thread of
      the parent or takes a lock that a thread of the parent held)
    - \c forkexitb has a static object whose destructor aborts in a child (as one that destroys a kernel object that
      the child does not have); the deliberate abort leaves no core file

    The exit-time code does nothing unless the module is armed with a marker descriptor with \c arm().  Before it blocks
    or aborts, it writes a marker line to that descriptor, so that the test sees deterministically that it ran; in the
    process that loaded the module it writes another marker and returns.  Each module registers a child fork handler (at a different rank) that calls
    qore_fork_child_exit_quickly() twice if requested with \c arm().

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
*/

#include <qore/Qore.h>

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <signal.h>
#include <sys/resource.h>
#include <unistd.h>

#if !defined(FORKEXIT_ID) || !defined(FORKEXIT_NAME) || !defined(FORKEXIT_NS) || !defined(FORKEXIT_ATEXIT) \
    || !defined(FORKEXIT_RANK)
#error FORKEXIT_ID, FORKEXIT_NAME, FORKEXIT_NS, FORKEXIT_ATEXIT and FORKEXIT_RANK must be defined
#endif

#define FORKEXIT_CAT2(a, b) a ## b
#define FORKEXIT_CAT(a, b) FORKEXIT_CAT2(a, b)
#define FORKEXIT_DESC_FUNC FORKEXIT_CAT(FORKEXIT_ID, _qore_module_desc)

#if defined(__GLIBC__) || defined(__APPLE__)
#define FORKEXIT_HAS_CXA_FINALIZE 1
//! runs the exit-time handlers of a library that is unloaded, with the lock of the atexit() handlers held
extern "C" void __cxa_finalize(void* dso);
#endif

namespace {
//! the descriptor that the exit-time code writes its marker to, -1 for none
std::atomic<int> marker_fd{-1};
//! true if the child fork handler requests that the child exits quickly
std::atomic<bool> request_quick_exit{false};
//! the process that loaded the module
pid_t init_pid = 0;
//! the registration of the fork handler
QoreForkHandlerRegistration* fork_reg = nullptr;
//! the namespace of the module
QoreNamespace* module_ns = nullptr;

//! writes a marker line to the marker descriptor, if any
void write_marker(const char* tag, const char* kind) {
    int fd = marker_fd.load();
    if (fd < 0) {
        return;
    }
    char buf[64];
    size_t len = strlen(tag);
    memcpy(buf, tag, len);
    buf[len++] = '-';
    size_t klen = strlen(kind);
    memcpy(buf + len, kind, klen);
    len += klen;
    buf[len++] = '\n';
    ssize_t rc = write(fd, buf, len);
    (void)rc;
}

//! the module's exit-time code: in a child created with fork(), it blocks forever (atexit) or aborts (destructor)
/** It does nothing unless the module is armed with a marker descriptor
*/
void run_exit_code() {
    if (marker_fd.load() < 0) {
        return;
    }
    if (getpid() == init_pid) {
        write_marker(FORKEXIT_NAME, "parent");
        return;
    }
#if FORKEXIT_ATEXIT
    write_marker(FORKEXIT_NAME, "hang");
    // blocks like code waiting for a thread that only existed in the parent; only a signal ends the process
    while (true) {
        pause();
    }
#else
    write_marker(FORKEXIT_NAME, "abort");
    // the abort is the expected outcome of this control case, not a crash: it leaves no core file, so that a core
    // file of a test run always means a real crash; the test sees the abort from the marker and the exit status
    struct rlimit no_core = {0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    abort();
#endif
}

#if FORKEXIT_ATEXIT
extern "C" void forkexit_atexit_handler() {
    run_exit_code();
}
#else
//! a static object whose destructor runs when the process exits
class ForkExitStatic {
public:
    ~ForkExitStatic() {
        run_exit_code();
    }
};
ForkExitStatic forkexit_static;
#endif

//! the child fork handler: requests a quick exit (twice: the call is idempotent)
void forkexit_fork_child(void* arg) {
    if (request_quick_exit.load()) {
        qore_fork_child_exit_quickly();
        qore_fork_child_exit_quickly();
    }
}

//! arm(int fd, bool request): sets the marker descriptor and whether the child handler requests a quick exit
/** The module writes to a copy of the descriptor, which stays open when the program's File objects are destroyed at
    the end of the main program; -1 disarms the module
*/
QoreValue f_arm(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 fd = get_param_value(args, 0).getAsBigInt();
    bool request = get_param_value(args, 1).getAsBool();
    int copy = -1;
    if (fd >= 0) {
        copy = dup(static_cast<int>(fd));
        if (copy < 0) {
            return xsink->raiseErrnoException("FORKEXIT-ERROR", errno, "dup() failed");
        }
    }
    int old = marker_fd.exchange(copy);
    if (old >= 0) {
        close(old);
    }
    request_quick_exit.store(request);
    return QoreValue();
}

//! request_now(): calls qore_fork_child_exit_quickly() in the parent, which must have no effect
QoreValue f_request_now(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    qore_fork_child_exit_quickly();
    return QoreValue();
}

//! the threads that use locks of the C library or of libqore while the process is copied
/** Never destroyed: a child created with fork() has a copy of the objects, but not the threads
*/
struct LockUsers {
    std::mutex m;
    std::condition_variable cond;
    std::vector<std::thread> threads;
    std::atomic<bool> stop{false};
    //! the number of the threads that run
    int ready = 0;

    //! starts a thread; returns when it runs
    /** @throw std::system_error the thread cannot be started
    */
    template <typename F>
    void start(F f) {
        std::unique_lock<std::mutex> l(m);
        int target = ready + 1;
        threads.emplace_back([this, f]() {
            f([this]() {
                std::lock_guard<std::mutex> l(m);
                ++ready;
                cond.notify_all();
            });
        });
        cond.wait(l, [this, target]() { return ready >= target; });
    }

    //! ends the threads
    void end() {
        {
            std::lock_guard<std::mutex> l(m);
            stop = true;
            cond.notify_all();
        }
        for (std::thread& t : threads) {
            t.join();
        }
        threads.clear();
        ready = 0;
        stop = false;
    }
};
LockUsers& lock_users = *new LockUsers;

//! use_exit_lock(int threads): starts threads that take the lock of the atexit() handlers again and again
/** @return false if the C library has no function that takes this lock without registering a handler
*/
QoreValue f_use_exit_lock(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
#ifdef FORKEXIT_HAS_CXA_FINALIZE
    int64 n = get_param_value(args, 0).getAsBigInt();
    try {
        for (int64 i = 0; i < n; ++i) {
            lock_users.start([](auto running) {
                // no library has this handle, so nothing is run or removed
                static char no_library;
                running();
                while (!lock_users.stop) {
                    __cxa_finalize(&no_library);
                }
            });
        }
    } catch (const std::system_error& e) {
        lock_users.end();
        return xsink->raiseException("FORKEXIT-ERROR", "cannot start a thread: %s", e.what());
    }
    return true;
#else
    return false;
#endif
}

//! a process-end callback that does nothing
void forkexit_end_callback(qore_process_end_e reason, void* arg) {
}

//! use_end_callbacks(int threads): starts threads that register and deregister process-end callbacks again and again
/** Every process takes the lock of the callbacks when it ends, also a child created with fork()
*/
QoreValue f_use_end_callbacks(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 n = get_param_value(args, 0).getAsBigInt();
    try {
        for (int64 i = 0; i < n; ++i) {
            lock_users.start([](auto running) {
                running();
                while (!lock_users.stop) {
                    int64_t id = qore_register_process_end_callback(forkexit_end_callback, nullptr);
                    if (id > 0) {
                        qore_deregister_process_end_callback(id);
                    }
                }
            });
        }
    } catch (const std::system_error& e) {
        lock_users.end();
        return xsink->raiseException("FORKEXIT-ERROR", "cannot start a thread: %s", e.what());
    }
    return QoreValue();
}

//! hold_stream(): starts a thread that holds the lock of the standard output stream until end_lock_users() is called
QoreValue f_hold_stream(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    try {
        lock_users.start([](auto running) {
            flockfile(stdout);
            running();
            {
                std::unique_lock<std::mutex> l(lock_users.m);
                lock_users.cond.wait(l, []() { return lock_users.stop.load(); });
            }
            funlockfile(stdout);
        });
    } catch (const std::system_error& e) {
        return xsink->raiseException("FORKEXIT-ERROR", "cannot start a thread: %s", e.what());
    }
    return QoreValue();
}

//! put_text(int size): leaves a text of the size given ("#" characters) in the buffer of the standard output stream
/** The stream gets a buffer that holds the text, so that nothing is written; a write of the text can be longer than a
    pipe has room for
*/
QoreValue f_put_text(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    // the stream uses the buffer until the process ends
    static char buf[1024 * 1024];
    int64 size = get_param_value(args, 0).getAsBigInt();
    if (size < 0 || size >= static_cast<int64>(sizeof(buf) / 2)) {
        return xsink->raiseException("FORKEXIT-ERROR", "invalid size");
    }
    fflush(stdout);
    if (setvbuf(stdout, buf, _IOFBF, sizeof(buf))) {
        return xsink->raiseException("FORKEXIT-ERROR", "setvbuf() failed");
    }
    std::string text(static_cast<size_t>(size), '#');
    if (fwrite(text.data(), 1, text.size(), stdout) != text.size()) {
        return xsink->raiseException("FORKEXIT-ERROR", "fwrite() failed");
    }
    return QoreValue();
}

//! report(string text): reports an unhandled exception with the text on the standard error stream
QoreValue f_report(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreStringNodeValueHelper text(get_param_value(args, 0));
    ExceptionSink report_xsink;
    report_xsink.raiseException("FORK-STREAMS", "%s", text->c_str());
    report_xsink.handleExceptions();
    return QoreValue();
}

//! end_lock_users(): ends the threads that use_exit_lock(), use_end_callbacks() and hold_stream() started
QoreValue f_end_lock_users(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    lock_users.end();
    return QoreValue();
}

//! exits_quickly(): returns qore_fork_child_exits_quickly()
QoreValue f_exits_quickly(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return qore_fork_child_exits_quickly();
}
}

static void forkexit_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    init_pid = getpid();
    module_ns = new QoreNamespace(FORKEXIT_NS);
    module_ns->addBuiltinVariant("arm", f_arm, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo, 2, bigIntTypeInfo,
        QORE_PARAM_NO_ARG, "fd", boolTypeInfo, QORE_PARAM_NO_ARG, "request");
    module_ns->addBuiltinVariant("request_now", f_request_now, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo);
    module_ns->addBuiltinVariant("exits_quickly", f_exits_quickly, QCF_NO_FLAGS, QDOM_PROCESS, boolTypeInfo);
    module_ns->addBuiltinVariant("use_exit_lock", f_use_exit_lock, QCF_NO_FLAGS, QDOM_PROCESS, boolTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "threads");
    module_ns->addBuiltinVariant("use_end_callbacks", f_use_end_callbacks, QCF_NO_FLAGS, QDOM_PROCESS,
        nothingTypeInfo, 1, bigIntTypeInfo, QORE_PARAM_NO_ARG, "threads");
    module_ns->addBuiltinVariant("hold_stream", f_hold_stream, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo);
    module_ns->addBuiltinVariant("put_text", f_put_text, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "size");
    module_ns->addBuiltinVariant("report", f_report, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo, 1, stringTypeInfo,
        QORE_PARAM_NO_ARG, "text");
    module_ns->addBuiltinVariant("end_lock_users", f_end_lock_users, QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo);
    fork_reg = qore_register_fork_handler(FORKEXIT_RANK, FORKEXIT_NAME, nullptr, nullptr, forkexit_fork_child,
        nullptr);
    if (!fork_reg) {
        xsink.outOfMemory();
        return;
    }
#if FORKEXIT_ATEXIT
    if (atexit(forkexit_atexit_handler)) {
        xsink.raiseException("MODULE-INIT-ERROR", "atexit() failed");
    }
#endif
}

static void forkexit_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(module_ns->copy());
}

static void forkexit_module_delete() {
    qore_unregister_fork_handler(fork_reg);
    fork_reg = nullptr;
    delete module_ns;
    module_ns = nullptr;
}

extern "C" DLLEXPORT void FORKEXIT_DESC_FUNC(QoreModuleInfo& mod_info) {
    mod_info.name = FORKEXIT_NAME;
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module whose exit-time code is not safe in a child process created with fork()";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = forkexit_module_init;
    mod_info.ns_init = forkexit_module_ns_init;
    mod_info.del = forkexit_module_delete;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}
