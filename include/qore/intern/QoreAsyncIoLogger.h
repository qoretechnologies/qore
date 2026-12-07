/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAsyncIoLogger.h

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

#ifndef _QORE_QOREASYNCIOLOGGER_H

#define _QORE_QOREASYNCIOLOGGER_H

#include <atomic>
#include <cstdarg>

//! The number of async I/O loggers set: the global one and those of the controllers
/** A message of the async I/O code can only be logged when it is not 0: the code that logs a message checks it
    first, so that a message that no logger takes costs no lock (a controller logs a message for every submission,
    for one).  Changed only with qore_async_io_note_logger_change().
*/
DLLLOCAL extern std::atomic<int> qore_async_io_logger_count;

//! Returns true if any async I/O logger is set; see qore_async_io_logger_count
static inline bool qore_async_io_any_logger() {
    return qore_async_io_logger_count.load(std::memory_order_acquire) > 0;
}

//! Counts the change of an async I/O logger (the global one or a controller's) from @a old_logger to @a new_logger
/** Called under the lock of the logger that is changed, so that the changes of one logger are counted in order.
*/
static inline void qore_async_io_note_logger_change(const void* old_logger, const void* new_logger) {
    if (!old_logger && new_logger) {
        qore_async_io_logger_count.fetch_add(1, std::memory_order_acq_rel);
    } else if (old_logger && !new_logger) {
        qore_async_io_logger_count.fetch_sub(1, std::memory_order_acq_rel);
    }
}

//! Sets the global async I/O logger
DLLLOCAL void qore_set_async_io_logger(QoreObject* logger_obj, ExceptionSink* xsink);

//! Publishes a logger that is set for every Program of the process (qore#8245)
/** The setters of the async I/O loggers (set_async_io_logger(), AsyncIoController::setLogger()) call it before they
    set the logger.  The calling code must be allowed to register the logger process-wide, as
    qore_check_process_wide_registration_of() decides (the error names \a what); then the logger is published with
    qore_freeze_published_objects(): the logger and the appenders, layouts and filters of the logger module
    (logger_bin) that it reaches are frozen, so that restricted code that is given them can log through them but
    cannot change, copy, serialize or delete them.  The classes of the logger module are resolved in the module's own
    namespace (QoreModuleInfo::ns), which no Program's declarations can shadow; if the module is loaded and they
    cannot be found there (another module injected in its place), \c SANDBOX-REGISTRATION-ERROR is raised.  An object
    of another class that the logger reaches is registered but not frozen.  Code that a sandbox governs publishes as
    qore_freeze_published_objects() does for it: only what its own sandbox created detached is frozen (qore#8574), and
    the objects of the host are registered.  Nothing is published for a null logger (the caller is checked only), and
    a logger that code that no sandbox governs published here before is not published again (the caller is checked
    only; see qore_object_private::WG_LOGGER_PUBLISHED).  The publication waits for no lock: a lock that another
    thread holds raises \c SANDBOX-REGISTRATION-BUSY, and the logger is then not to be set; two threads that set the
    same logger for the first time at once can make each other's publication busy.  A publication that is refused
    marks nothing as shared; one refused as busy while the graph is being registered can leave objects registered, as
    qore_freeze_published_objects() can.  It runs before the caller takes the lock of the logger that it sets.

    @return 0 if the logger may be set, -1 if an exception was raised in \a xsink
*/
DLLLOCAL int qore_publish_async_io_logger(const char* what, QoreObject* logger_obj, ExceptionSink* xsink);

//! Returns the wrapped logger object (referenced), or nullptr
DLLLOCAL QoreObject* qore_get_async_io_logger_object();

//! Logs a message via the global async I/O logger, or the global controller's logger if it is not set
/** Uses snapshot+ref pattern: briefly locks to ref the logger, releases lock,
    then calls Qore methods (isEnabledFor, logArgs) outside the lock.
    Safe to call while holding other locks.

    When no global async I/O logger is set (see set_async_io_logger()), the message goes to the logger of the
    global @ref Qore::AsyncIoController "AsyncIoController" (AsyncIoController::setLogger(), which HttpServer
    sets), so QUIC and HTTP/3 diagnostics reach an application that only configured the controller; it is
    dropped only when neither is set.
*/
DLLLOCAL void qore_async_io_log(int level, const char* fmt, ...);

//! Logs a message via the global async I/O controller's own logger, if it has one
/** Does not fall back to the global async I/O logger, so the two fallbacks cannot recurse.

    @param logger_xsink if not null, receives an exception that the logger raises; otherwise it is discarded

    @return true if the message was handed to the controller's logger; false if the controller has no logger or its
    logger cannot take the message, because its Program is being torn down (qore#7698)
*/
DLLLOCAL bool qore_async_io_controller_log_v(int level, const char* fmt, va_list args,
    ExceptionSink* logger_xsink = nullptr);

//! va_list variant for forwarding from other variadic functions
/** @param logger_xsink if not null, receives an exception that the logger raises; otherwise it is discarded

    @return false if there is no logger to take the message (neither the global async I/O logger nor the global
    controller's logger), or if neither can take it, because its Program is being torn down (a global async I/O
    logger that cannot take it leaves it to the global controller's logger; qore#7698); a logger that is not enabled
    for the level counts as taking it, as does one that raises an exception
*/
DLLLOCAL bool qore_async_io_log_v(int level, const char* fmt, va_list args, ExceptionSink* logger_xsink = nullptr);

//! Cleanup (called from qore_cleanup())
DLLLOCAL void qore_async_io_logger_cleanup();

// --- Low-level C trace for async I/O debugging ---
//
// Usage:  ASYNC_IO_TRACE("Phase2 SKIP key='%s' ready=%d\n", key.c_str(), ready);
//
// Compiled in when DEBUG or DEBUG_ASYNC_IO is defined.
// DEBUG_ASYNC_IO can be enabled independently in optimized builds via:
//   cmake -DCMAKE_CXX_FLAGS="-DDEBUG_ASYNC_IO" ...
//
// Enabled at runtime by setting QORE_ASYNC_IO_TRACE=1 env var.
// Output goes to stderr with a "[ASYNC-IO]" prefix and microsecond timestamp.
// When compiled out (default optimized builds), zero cost.

#if defined(DEBUG) || defined(DEBUG_ASYNC_IO)

//! Returns true if async I/O tracing is enabled (cached env var check)
DLLLOCAL bool qore_async_io_trace_enabled();

//! Writes a trace line to stderr (only if tracing is enabled)
DLLLOCAL void qore_async_io_trace(const char* fmt, ...)
#ifdef __GNUC__
    __attribute__((format(printf, 1, 2)))
#endif
    ;

#define ASYNC_IO_TRACE(...) do { \
    if (qore_async_io_trace_enabled()) { \
        qore_async_io_trace(__VA_ARGS__); \
    } \
} while (0)

#else
#define ASYNC_IO_TRACE(...) ((void)0)
#endif

#endif // _QORE_QOREASYNCIOLOGGER_H
