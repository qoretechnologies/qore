/* -*- indent-tabs-mode: nil -*- */
/*
    QoreAsyncIoLogger.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreLoggerBridge.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/qore_thread_intern.h"
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <pthread.h>
#include <cstring>
#include <vector>

std::atomic<int> qore_async_io_logger_count{0};

// the ThreadPool class (QC_ThreadPool.qpp)
DLLLOCAL extern qore_classid_t CID_THREADPOOL;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> async_io_logger_lock_storage;
static QoreThreadLock& async_io_logger_lock = async_io_logger_lock_storage.value;
static QoreLoggerBridge* async_io_logger = nullptr;
// the logger can be set in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> async_io_logger_fork_handler(async_io_logger_lock, QFLR_LEAF,
    "async_io_logger");

//! the classes of the logger module (logger_bin) whose objects a published logger reaches and that are frozen with it,
//! by their names in the module's own namespace (Qore::Logger)
static constexpr const char* qore_logger_module_classes[] = {
    "LoggerAppender",
    // the queue of an appender, which its member holds: processing its events changes the appender (qore#8245)
    "LoggerAppenderQueue",
    "LoggerLayout",
    "LoggerFilter",
};

int qore_publish_async_io_logger(const char* what, QoreObject* logger_obj, ExceptionSink* xsink) {
    assert(xsink);
    QoreValue registered(logger_obj);
    // a logger that a setter published before for code that no sandbox governs is not published again: what it
    // reached then stays frozen (the marks are never cleared), and a server that restores it on its cleanup path
    // cannot fail as busy (qore#8245); the caller is checked, and what was attached to the logger since is registered,
    // as for any registration (qore#7745)
    if (!logger_obj || qore_object_private::get(*logger_obj)->isLoggerPublished()) {
        return qore_check_process_wide_registration_of(what, &registered, 1, xsink);
    }
    std::vector<qore_classid_t> cids;
    try {
        cids.reserve(2 + sizeof(qore_logger_module_classes) / sizeof(qore_logger_module_classes[0]));
        cids.push_back(CID_LOGGERINTERFACEBASE);
        // the worker pool of a queue that processes the events in other threads (LoggerAppenderQueueThreadPool):
        // stopping it or submitting tasks to it changes how every Program's events are processed (qore#8245)
        cids.push_back(CID_THREADPOOL);
        // the classes of the logger module are found by name in the module's own namespace, the static namespace
        // that it registered (QoreModuleInfo::ns), from which each Program gets copies with the same class IDs: not in
        // a Program's namespace, where code with a namespace of its own could shadow them and so change what is
        // frozen.  If the module is not loaded, no object of its classes exists, and only the logger is frozen
        // the binary module's own name (QoreModuleInfo::name), which the Logger user module reexports
        QoreAbstractModule* mod = QMM.findModule("logger_bin");
        if (mod) {
            // a module of that name whose classes cannot be found (one that trusted code injected in its place) fails
            // closed: the logger is not set, rather than set with what it reaches left unfrozen
            const QoreNamespace* ns = mod->isBuiltin() ? static_cast<QoreBuiltinModule*>(mod)->getModuleNamespace()
                : nullptr;
            for (const char* name : qore_logger_module_classes) {
                const QoreClass* cls = ns ? ns->findLocalClass(name) : nullptr;
                if (!cls) {
                    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "%s: the logger cannot be published: class "
                        "'%s' of module 'logger_bin' cannot be found in the module's namespace", what, name);
                    return -1;
                }
                cids.push_back(cls->getID());
            }
        }
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    // only a publication of code that no sandbox governs freezes the objects of the host that the logger reaches: one
    // of code that a sandbox governs freezes only what its own sandbox created detached (qore#8574), so the logger is
    // recorded as published only by the former, and is published in full when such code sets it (qore#8245)
    bool governed = qore_caller_is_sandboxed();
    // the publication makes the admission of the caller (qore#7745), checks the logger's graph before it marks
    // anything, and marks nothing as shared if it is refused; the threads that log with the logger lock the appenders
    // for each line, so the publication waits for the locks of the objects, as the registration of a logger does
    // (qore#9880)
    if (qore_freeze_published_objects_intern(registered, cids.data(), cids.size(), false, false, nullptr, false,
            xsink, what, true)) {
        return -1;
    }
    if (!governed) {
        qore_object_private::get(*logger_obj)->setLoggerPublished();
    }
    return 0;
}

void qore_set_async_io_logger(QoreObject* logger_obj, ExceptionSink* xsink) {
    // Type safety is enforced at the Qore level via *LoggerInterfaceBase parameter type
    QoreLoggerBridge* old_logger;
    {
        AutoLocker al(async_io_logger_lock);
        old_logger = async_io_logger;
        async_io_logger = logger_obj ? new QoreLoggerBridge(logger_obj) : nullptr;
        qore_async_io_note_logger_change(old_logger, async_io_logger);
    }
    // Deref old bridge outside lock — destructor may call Qore user code
    if (old_logger) {
        old_logger->deref(xsink);
    }
}

// process-wide registry getter (qore#8245)
QoreObject* qore_get_async_io_logger_object() {
    AutoLocker al(async_io_logger_lock);
    if (async_io_logger) {
        QoreObject* obj = async_io_logger->getObject();
        obj->ref();
        return obj;
    }
    return nullptr;
}

bool qore_async_io_log_v(int level, const char* fmt, va_list args, ExceptionSink* logger_xsink) {
    if (!qore_async_io_any_logger()) {
        return false;
    }
    QoreLoggerBridge* lgr;
    {
        AutoLocker al(async_io_logger_lock);
        lgr = async_io_logger;
        if (lgr) {
            lgr->ref();
        }
    }
    if (lgr) {
        // logs outside the lock (calls Qore methods); an exception that the logger raises is the caller's to report
        QoreLoggerBridgeLoggedHolder holder(lgr, logger_xsink != nullptr);
        // the arguments are copied, as they may be rendered again for the global controller's logger
        va_list own_args;
        va_copy(own_args, args);
        bool logged = lgr->logV(level, fmt, own_args, logger_xsink);
        va_end(own_args);
        if (logged) {
            return true;
        }
        // the logger cannot take the message, because its Program is being torn down: the global controller's logger
        // is tried, as when there is no global async I/O logger, and then the caller reports the message (qore#7698)
    }
    // no global async I/O logger that can take the message: use the global controller's logger, if it has one
    return qore_async_io_controller_log_v(level, fmt, args, logger_xsink);
}

void qore_async_io_log(int level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    qore_async_io_log_v(level, fmt, args);
    va_end(args);
}

void qore_async_io_logger_cleanup() {
    QoreLoggerBridge* old_logger;
    {
        AutoLocker al(async_io_logger_lock);
        old_logger = async_io_logger;
        async_io_logger = nullptr;
        qore_async_io_note_logger_change(old_logger, nullptr);
    }
    // Deref outside lock — destructor may call Qore user code
    if (old_logger) {
        ExceptionSink xsink;
        old_logger->deref(&xsink);
    }
}

// --- Low-level C trace for async I/O debugging ---
#if defined(DEBUG) || defined(DEBUG_ASYNC_IO)

// read once, on the first call, without a static initialization guard (see QoreLazyValue); the I/O threads of
// several controllers call this concurrently
static constinit QoreLazyValue<bool> async_io_trace([]() -> bool {
    QoreEnvironmentValue val("QORE_ASYNC_IO_TRACE");
    return val && val.c_str()[0] == '1';
});

bool qore_async_io_trace_enabled() {
    return async_io_trace.get();
}

// the operating system's ID of the calling thread
static long async_io_trace_tid() {
#if defined(__linux__)
    return static_cast<long>(syscall(SYS_gettid));
#elif defined(__APPLE__)
    // SYS_gettid is another system call on macOS, and syscall() is deprecated there
    uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<long>(tid);
#else
    return static_cast<long>(q_gettid());
#endif
}

void qore_async_io_trace(const char* fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    long tid = async_io_trace_tid();
    char prefix[128];
    int plen = snprintf(prefix, sizeof(prefix),
        "[ASYNC-IO %04d-%02d-%02d %02d:%02d:%02d.%06ld tid=%ld] ",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000, tid);
    if (plen < 0) plen = 0;
    if (plen >= (int)sizeof(prefix)) plen = sizeof(prefix) - 1;
    char body[4096];
    va_list args;
    va_start(args, fmt);
    int blen = vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);
    if (blen < 0) blen = 0;
    if (blen >= (int)sizeof(body)) blen = sizeof(body) - 1;
    // the names and text that the code that submitted work chose stay on the trace line (qore#7216): the line
    // breaks of the body are escaped, except the one that ends it
    bool nl = blen > 0 && body[blen - 1] == '\n';
    QoreString line(prefix, (size_t)plen);
    qore_append_line_safe_text(line, body, (size_t)(nl ? blen - 1 : blen), false);
    if (nl) {
        line.concat('\n');
    }
    // Single atomic write — no interleaving between threads
    fputs(line.c_str(), stderr);
}

#endif // DEBUG || DEBUG_ASYNC_IO
