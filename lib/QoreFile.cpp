/*
    QoreFile.cpp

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
#include <qore/QoreFile.h>
#include <qore/QoreSocketObject.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/qore_qf_private.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/QC_FilePollOperation.h"
#include "qore/intern/QC_File.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/ModuleInfo.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreOpenFlags.h"

#include <cerrno>
#include <chrono>
#include <fcntl.h>
#ifndef _Q_WINDOWS
#include <sys/param.h>
#endif
#if defined(__linux__) && defined(O_TMPFILE)
#include <sys/vfs.h>
// unnamed files: open() with O_TMPFILE and linkat() (qore#8259)
#define QORE_HAVE_UNNAMED_FILES 1
#ifndef PROC_SUPER_MAGIC
#define PROC_SUPER_MAGIC 0x9fa0
#endif
#endif
#ifdef __linux__
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <sys/acl.h>
#endif
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#ifndef _Q_WINDOWS
#include <pthread.h>
#endif

#ifdef DEBUG
std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_fd_wait_hook{nullptr};
std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_fd_wait_hold_hook{nullptr};
std::atomic<qore_dbg_fd_wait_hook_t> qore_dbg_file_read_start_hook{nullptr};
std::atomic<qore_dbg_file_read_ready_hook_t> qore_dbg_file_read_ready_hook{nullptr};

void qore_dbg_fd_wait(int fd) {
    if (qore_dbg_fd_wait_hook_t hook = qore_dbg_fd_wait_hook.load()) {
        hook(fd);
    }
}

void qore_dbg_file_read_wait(int fd) {
    qore_dbg_fd_wait(fd);
    if (qore_dbg_fd_wait_hook_t hook = qore_dbg_fd_wait_hold_hook.load()) {
        hook(fd);
    }
}

void qore_dbg_file_read_no_data(int fd) {
    if (qore_dbg_fd_wait_hook_t hook = qore_dbg_fd_wait_hold_hook.load()) {
        hook(fd);
    }
}

void qore_dbg_file_read_start(int fd) {
    if (qore_dbg_fd_wait_hook_t hook = qore_dbg_file_read_start_hook.load()) {
        hook(fd);
    }
}

void qore_dbg_file_read_end(int fd) {
    if (qore_dbg_fd_wait_hook_t hook = qore_dbg_fd_wait_hold_hook.load()) {
        hook(fd);
    }
}

void qore_dbg_file_read_ready(int fd) {
    if (qore_dbg_file_read_ready_hook_t hook = qore_dbg_file_read_ready_hook.load()) {
        hook(fd);
    }
}

namespace {
//! The rendezvous of qore_dbg_file_redirect_rendezvous()
struct QoreDbgFileRedirectRendezvous {
    std::mutex m;
    std::condition_variable cv;
    //! the calls still to arrive; 0 when no rendezvous is armed or when all have arrived
    int pending = 0;
    int count = 0;
    int timeout_ms = 0;
    int arrived = 0;
    int timed_out = 0;
    QoreDbgFileRedirectOutcome outcome = QDFR_NONE;
    //! the calls waiting for the first lock of their two files, by File, while a rendezvous is armed
    std::map<const void*, int> waiters;
};

// never destroyed: a thread can redirect a file while the process exits
QoreDbgFileRedirectRendezvous* dbg_redirect_rendezvous = new QoreDbgFileRedirectRendezvous;
}

void qore_dbg_file_redirect_rendezvous(int count, int timeout_ms) {
    std::lock_guard<std::mutex> l(dbg_redirect_rendezvous->m);
    QoreDbgFileRedirectRendezvous& r = *dbg_redirect_rendezvous;
    r.pending = r.count = count;
    r.timeout_ms = timeout_ms;
    r.arrived = r.timed_out = 0;
    r.outcome = QDFR_NONE;
    r.waiters.clear();
}

QoreDbgFileRedirectOutcome qore_dbg_file_redirect_rendezvous_wait(int timeout_ms) {
    std::unique_lock<std::mutex> l(dbg_redirect_rendezvous->m);
    QoreDbgFileRedirectRendezvous& r = *dbg_redirect_rendezvous;
    r.cv.wait_for(l, std::chrono::milliseconds(timeout_ms), [&r] () { return r.outcome != QDFR_NONE; });
    return r.outcome;
}

void qore_dbg_file_redirect_rendezvous_result(int& arrived, int& timed_out, QoreDbgFileRedirectOutcome& outcome) {
    std::lock_guard<std::mutex> l(dbg_redirect_rendezvous->m);
    arrived = dbg_redirect_rendezvous->arrived;
    timed_out = dbg_redirect_rendezvous->timed_out;
    outcome = dbg_redirect_rendezvous->outcome;
}

void qore_dbg_file_redirect_lock_wait(const void* lock, bool waiting) {
    std::lock_guard<std::mutex> l(dbg_redirect_rendezvous->m);
    QoreDbgFileRedirectRendezvous& r = *dbg_redirect_rendezvous;
    // counted only while a rendezvous waits for its outcome
    if (!r.count || r.outcome != QDFR_NONE) {
        return;
    }
    if (waiting) {
        ++r.waiters[lock];
        // a call at the rendezvous that holds this lock can continue
        r.cv.notify_all();
    } else {
        auto i = r.waiters.find(lock);
        if (i != r.waiters.end() && !--i->second) {
            r.waiters.erase(i);
        }
    }
}

void qore_dbg_file_redirect_locked(const void* lock) {
    std::unique_lock<std::mutex> l(dbg_redirect_rendezvous->m);
    QoreDbgFileRedirectRendezvous& r = *dbg_redirect_rendezvous;
    if (!r.pending) {
        return;
    }
    --r.pending;
    ++r.arrived;
    r.cv.notify_all();
    // a call that waits for this lock blocks until this call releases it, so it cannot arrive here meanwhile
    auto decided = [&r, lock] () {
        return r.outcome != QDFR_NONE || r.arrived >= r.count || r.waiters.find(lock) != r.waiters.end();
    };
    bool in_time = r.cv.wait_for(l, std::chrono::milliseconds(r.timeout_ms), decided);
    if (r.outcome == QDFR_NONE) {
        if (!in_time) {
            ++r.timed_out;
            r.outcome = QDFR_TIMEOUT;
        } else {
            r.outcome = r.arrived >= r.count ? QDFR_ARRIVED : QDFR_WAITER;
        }
        r.cv.notify_all();
    }
}
#endif

int qore_fd_wait_ready(int fd, bool read, ExceptionSink* xsink, const char* operation) {
#ifdef DEBUG
    qore_dbg_fd_wait(fd);
#endif
#ifdef HAVE_POLL
    // on Linux and macOS, readiness means that a read returns data or the end of the input, and that a write of up
    // to PIPE_BUF bytes to a pipe or a named pipe is taken whole and a longer one in part (see FileStreamIo.h), so
    // the read or write that follows does not return EAGAIN again, unless another holder of the descriptor has taken
    // the data or the room first; the next wait then waits for more
    struct pollfd pfd = {fd, static_cast<short>(read ? POLLIN : POLLOUT), 0};
    if (xsink) {
        // the wait ends at once when the thread is cancelled or its Program is interrupted; a named pipe is waited on
        // with select(2) on Darwin, where poll(2) misses its hang-up (see QorePollCompat.h)
        int rc = qore_quiescent_cancellable_poll(&pfd, 1, -1, xsink, operation);
        if (rc == QORE_POLL_CANCELLED) {
            return QORE_POLL_CANCELLED;
        }
        return rc < 0 ? -1 : 0;
    }
    while (true) {
        int rc = qore_poll_compat(&pfd, 1, -1);
        if (rc >= 0) {
            return 0;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
#else
    (void)fd;
    (void)read;
    (void)xsink;
    (void)operation;
    errno = ENOSYS;
    return -1;
#endif
}

int qore_fd_write_all(int fd, const void* data, size_t len, ExceptionSink* xsink, const char* operation) {
    const char* p = static_cast<const char*>(data);
    size_t written = 0;
    // only a wait for room is a cancellation point: output that the descriptor takes at once is written as before,
    // also by a thread that has been cancelled
    while (written < len) {
        ssize_t rc = ::write(fd, p + written, std::min(len - written, QORE_FD_IO_MAX_SIZE));
        if (rc > 0) {
            written += static_cast<size_t>(rc);
            continue;
        }
        if (!rc) {
            // write(2) returns 0 only for an empty write
            errno = EIO;
            return -1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (qore_qf_private::wouldBlock(errno)) {
            int wait_rc = qore_fd_wait_ready(fd, false, xsink, operation);
            if (wait_rc) {
                return wait_rc;
            }
            continue;
        }
        return -1;
    }
    return 0;
}

int qore_stdio_write(FILE* fp, const char* data, size_t len, ExceptionSink* xsink, const char* operation) {
#ifdef _Q_WINDOWS
    // descriptors are not nonblocking on Windows; the text is written with the stream
    (void)xsink;
    (void)operation;
    int rc = (len && fwrite(data, 1, len, fp) != len) ? -1 : 0;
    if (fflush(fp)) {
        rc = -1;
    }
    return rc;
#else
    QoreStdStreamLocker locker(fp);
    if (locker.isLost()) {
        // a thread of the parent process was using the stream when this process was created with fork()
        return qore_fd_write_all(locker.getDescriptor(), data, len, xsink, operation);
    }
    int fd = fileno(fp);
    // text that other code has left in the stream's buffer is written first, so that the output stays in order; a
    // flush that finds a nonblocking descriptor full is made again once there is room: a C library that keeps the
    // text that it could not write writes it then (the GNU C library drops it)
    while (fflush(fp)) {
        if (!qore_qf_private::wouldBlock(errno)) {
            break;
        }
        clearerr(fp);
        int wait_rc = qore_fd_wait_ready(fd, false, xsink, operation);
        if (wait_rc) {
            return wait_rc;
        }
    }
    return qore_fd_write_all(fd, data, len, xsink, operation);
#endif
}

class FileReadPollState : public AbstractPollState {
public:
    DLLLOCAL FileReadPollState(ExceptionSink* xsink, qore_qf_private* file, ssize_t size) : file(file), size(size) {
        if (size > 0 && qore_sb_check_large_alloc(static_cast<size_t>(size), xsink, "startPollRead()")) {
            return;
        }
        if (size > 0 && bin->preallocate(size, xsink)) {
            return;
        }
    }

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink) {
        if (received == size) {
            return 0;
        }

        size_t to_read;
        if (size < 0) {
            to_read = DEFAULT_FILE_BUFSIZE;
        } else {
            to_read = size - received;
        }

        // do not allow more than 10 loops at a time
        unsigned loop = 0;

        while (true) {
            // ensure buffer space for read
            {
                ssize_t diff = bin->size() - received;
                assert(diff >= 0);
                diff = to_read - diff;
                if (diff > 0) {
                    if (bin->preallocate(bin->size() + diff, xsink)) {
                        return -1;
                    }
                }
            }
            // the ends recorded before the read (see qore_qf_private::clearFifoEndRead())
            uint64_t seq = qore_qf_private::fifoSeqBeforeRead();
            ssize_t rc = ::read(file->fd,
                reinterpret_cast<void*>(const_cast<char*>(reinterpret_cast<const char*>(bin->getPtr()) + received)),
                std::min(to_read, QORE_FD_IO_MAX_SIZE));

            if (rc >= 0) {
                // the end of a named pipe is recorded for the file's later waits (see qore_qf_private::fifo_end_read)
                file->noteReadResult(rc, to_read, seq);
                received += rc;
                if (received == size || !rc) {
                    bin->setSize(received);
                    break;
                }
                // do not allow more than 10 loops at a time
                if (++loop >= 10) {
                    return SOCK_POLLIN;
                }
                // do another read
                continue;
            }
            if (errno == EINTR) {
                // do not allow more than 10 loops at a time
                if (++loop >= 10) {
                    return SOCK_POLLIN;
                }
                continue;
            }
            if (errno == EAGAIN
    #ifdef EWOULDBLOCK
                || errno == EWOULDBLOCK
    #endif
            ) {
                // a named pipe whose end a read returned has a writer again
                file->clearFifoEndRead(seq);
                return SOCK_POLLIN;
            }
            xsink->raiseErrnoException("FILE-READ-ERROR", errno, "error while executing non-blocking read");
            return -1;
        }

        return 0;
    }

    //! Returns the data read
    DLLLOCAL virtual QoreValue takeOutput() {
        QoreValue rv = bin.release();
        bin = nullptr;
        return rv;
    }

private:
    qore_qf_private* file;
    ssize_t size;
    size_t received = 0;
    SimpleRefHolder<BinaryNode> bin = new BinaryNode();
};

AbstractPollState* qore_qf_private::startRead(ExceptionSink* xsink, ssize_t bytes) {
    return new FileReadPollState(xsink, this, bytes);
}

int FileReadPollOperationBase::initIntern(ExceptionSink* xsink) {
    assert(file->priv->m.trylock());

    // throw an exception and exit if the object is no longer open or valid
    if (file->priv->checkOpen(xsink)) {
        return -1;
    }

    if (file->priv->setNonBlock(xsink)) {
        return -1;
    }

    set_non_block = true;
    return 0;
}

QoreHashNode* FileReadPollOperationBase::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(file->priv->m);

    // throw an exception and exit if the object is no longer open or valid
    if (file->priv->checkOpen(xsink)) {
        return nullptr;
    }

    if (!poll_state) {
        return nullptr;
    }

    // resolve the text encoding at the position where the read starts, before the first read sets start_passed
    // (qore#9025)
    if (to_string && !text_enc_resolved) {
        text_enc_resolved = true;
        bool can_bom = file->priv->canStartWithBom();
        at_text_start = can_bom && file->priv->atTextStart();
        text_enc = file->priv->getTextEncoding(at_text_start);
        name_enc = file->priv->getMessageEncoding(text_enc);
    }

    // see if we are able to continue
    int rc = poll_state->continuePoll(xsink);
    //printd(5, "FileReadPollOperationBase::continuePoll() state: %s rc: %d (exp: %d)\n", getStateImpl(), rc,
    //    (int)*xsink);
    if (!rc) {
        // get output data
        SimpleRefHolder<BinaryNode> d(poll_state->takeOutput().get<BinaryNode>());
        bool ok = true;
        if (to_string) {
            size_t len = d->size();
            char* buf = reinterpret_cast<char*>(d->giveBuffer());
            char* nbuf = reinterpret_cast<char*>(q_realloc(buf, len + 1));
            if (!nbuf) {
                xsink->outOfMemory();
                ok = false;
            } else {
                nbuf[len] = '\0';
                const QoreEncoding* enc = text_enc ? text_enc : file->getEncoding();
                const QoreEncoding* const read_enc = enc;
                SimpleRefHolder<QoreStringNode> str(new QoreStringNode(nbuf, len, len + 1, enc));
                if (at_text_start && len) {
                    q_remove_bom(*str, enc);
                    if (enc != read_enc && !qore_encoding_private::get(*read_enc)->iconv_source_code.empty()
                            && file->priv->charset == read_enc) {
                        file->priv->line_bom_enc = enc;
                    }
                }
                // a character cut off by the limit of bytes read is not an error
                if (q_check_read_text(**str, enc == read_enc ? name_enc : nullptr, file->priv->encoding_errors,
                        "ReadOnlyFile", "startPollRead", "text read", xsink, 0,
                        max_bytes > 0 && len == static_cast<size_t>(max_bytes))) {
                    ok = false;
                } else {
                    qore_poll_output_set(this, data, static_cast<SimpleValueQoreNode*>(str.release()));
                }
            }
        } else {
            qore_poll_output_set(this, data, static_cast<SimpleValueQoreNode*>(d.release()));
        }
        if (ok) {
            state = FPS_READ_DONE;
        }
    }
    if (*xsink || !rc) {
        // release the AbstractPollState value
        poll_state.reset();
        file->priv->clearNonBlock(xsink);
        set_non_block = false;
        return nullptr;
    }
    return getSocketPollInfoHash(xsink, rc);
}

FileReadPollOperation::FileReadPollOperation(ExceptionSink* xsink, File* file, const char* path, ssize_t size,
        bool to_string) : FileReadPollOperationBase(file, to_string), path(path), size(size) {
    max_bytes = size;
    // the file is opened directly below, so the sandbox policy must be checked here as for QoreFile::open2()
    if (qore_qf_private::checkOpenAccess(path, O_RDONLY, xsink)) {
        return;
    }

    AutoLocker al(file->priv->m);
    if (file->priv->setNonBlock(xsink, false)) {
        return;
    }
    set_non_block = true;

#ifdef _Q_WINDOWS
    // FIXME: implement non-blocking I/O (overlapped) for QoreFile on Windows
    if (file->priv->open_intern(path, O_RDONLY, 0, file->priv->charset, xsink)) {
#else
    if (file->priv->open_intern(path, O_RDONLY | O_NONBLOCK, 0, file->priv->charset, xsink)) {
#endif
        if (!*xsink) {
            xsink->raiseErrnoException("FILE-OPEN-ERROR", errno, "failed to open file: '%s'",
                qore_msg_path(path).c_str());
        }
        file->priv->clearNonBlock(xsink);
        set_non_block = false;
        return;
    }

    poll_state.reset(file->priv->startRead(xsink, size));
    if (*xsink) {
        file->priv->clearNonBlock(xsink);
        set_non_block = false;
        return;
    }

    if (poll_state) {
        state = FPS_READING;
    } else {
        state = FPS_READ_DONE;
        file->priv->clearNonBlock(xsink);
        set_non_block = false;
    }
}

int qore_qf_private::setNonBlockingIo(bool non_blocking, ExceptionSink* xsink) {
    assert(xsink);
    // ignore call when descriptor already closed
    if (fd == -1) {
        assert(*xsink);
        return -1;
    }

#ifdef _Q_WINDOWS
    u_long mode = non_blocking ? 1 : 0;
    int rc = ioctlsocket(fd, FIONBIO, &mode);
    if (check_windows_rc(rc)) {
        qore_socket_error(xsink, "FILE-IO-ERROR", "error in ioctlsocket(FIONBIO)");
        return -1;
    }
#else
    int arg;
    // get descriptor status flags
    if ((arg = fcntl(fd, F_GETFL, 0)) < 0) {
        qore_socket_error(xsink, "FILE-IO-ERROR", "error in fcntl() getting descriptor status flag");
        return -1;
    }

    if (non_blocking) { // set non-blocking
        arg |= O_NONBLOCK;
    } else { // set blocking
        arg &= ~O_NONBLOCK;
    }

    if (fcntl(fd, F_SETFL, arg) < 0) {
        qore_socket_error(xsink, "FILE-IO-ERROR", "error in fcntl() setting descriptor status flag");
        return -1;
    }
#endif

    //printd(5, "qore_qf_private::setNonBlockingIo() set: %d\n", non_blocking);
    return 0;
}

QoreFile::QoreFile(const QoreEncoding *cs) : priv(new qore_qf_private(cs)) {
}

QoreFile::~QoreFile() {
   delete priv;
}

#ifdef HAVE_STRUCT_FLOCK
int QoreFile::lockBlocking(struct flock& fl, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open) {
        xsink->raiseException("FILE-LOCK-ERROR", "the file has not been opened");
        return -1;
    }

    // We cannot use F_SETLKW because thread cancellation and program interrupts
    // are cooperative (atomic flags) and don't send signals, so F_SETLKW would
    // block indefinitely with no way to check for cancellation, and a record lock
    // offers nothing that could be polled for.  Instead we retry F_SETLK every 50ms,
    // which keeps reasonable fairness under contention; the wait between attempts
    // ends at once when the thread is cancelled or its Program is interrupted.
    while (true) {
        // Check for cancellation or program interrupt
        if (qore_check_cancel(xsink, "file lock")) {
            return -1;
        }

        // Try non-blocking lock
        int rc = fcntl(priv->fd, F_SETLK, &fl);
        if (rc == 0) {
            return 0;  // Lock acquired
        }

        // If lock is held by another process, wait and retry
        if (rc == -1 && (errno == EACCES || errno == EAGAIN)) {
            // Short retry interval for fairness under contention
            if (qore_cancellable_sleep(50000, xsink, "file lock") && *xsink) {
                return -1;
            }
            continue;
        }

        // Handle EINTR
        if (rc == -1 && errno == EINTR) {
            continue;
        }

        // Other errors
        if (rc == -1) {
            xsink->raiseErrnoException("FILE-LOCK-ERROR", errno, "the call to fcntl(F_SETLK) failed");
            return -1;
        }
    }
}

//! perform a file lock operation, does not block
int QoreFile::lock(const struct flock& fl, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open) {
        xsink->raiseException("FILE-LOCK-ERROR", "the file has not been opened");
        return -1;
    }

    int rc;
    while (true) {
        rc = fcntl(priv->fd, F_SETLK, &fl);
        // repeat if interrupted
        if (!rc || (rc == -1 && errno != EINTR))
        break;
    }
    // only raise an exception if the lock failed for a reason other than
    // that it is already locked by someone else
    if (rc == -1 && errno != EACCES && errno != EAGAIN)
        xsink->raiseErrnoException("FILE-LOCK-ERROR", errno, "the call to fcntl(F_SETLK) failed");

    return rc;
}

//! get lock info operation, does not block
int QoreFile::getLockInfo(struct flock& fl, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open) {
        xsink->raiseException("FILE-LOCK-ERROR", "the file has not been opened");
        return -1;
    }

    int rc;
    while (true) {
        rc = fcntl(priv->fd, F_GETLK, &fl);
        // repeat if interrupted
        if (!rc || (rc == -1 && errno != EINTR))
        break;
    }
    if (rc)
        xsink->raiseErrnoException("FILE-LOCK-ERROR", errno, "the call to fcntl(F_GETLK) failed");

    return rc;
}
#endif

#ifdef HAVE_PWD_H
int QoreFile::chown(uid_t owner, gid_t group, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open) {
        xsink->raiseException("FILE-CHOWN-ERROR", "the file has not been opened");
        return -1;
    }

    // changing the owner is a write to the file, whatever access it was opened with; the sandbox policy must allow
    // it as for chown(), for the file that the descriptor refers to (qore#8259)
    if (priv->checkAttributeChangePolicy("change the owner of", xsink)) {
        return -1;
    }

    int rc = fchown(priv->fd, owner, group);
    if (rc)
        xsink->raiseErrnoException("FILE-CHOWN-ERROR", errno, "the chown(%d, %d) operation failed", owner, group);

    return rc;
}
#endif

int qore_qf_private::chmod(int mode, ExceptionSink* xsink) {
    AutoLocker al(m);
    if (checkNonBlock(xsink)) {
        return -1;
    }

    if (!is_open) {
        xsink->raiseException("FILE-CHMOD-ERROR", "the file has not been opened");
        return -1;
    }

    // changing the mode is a write to the file, whatever access it was opened with; the sandbox policy must allow it
    // as for chmod()
    if (checkAttributeChangePolicy("change the mode of", xsink)) {
        return -1;
    }

#ifdef _Q_WINDOWS
    (void)mode;
    xsink->raiseException("FILE-CHMOD-ERROR", "the mode of an open file cannot be changed on this platform");
    return -1;
#else
    if (fchmod(fd, (mode_t)mode)) {
        xsink->raiseErrnoException("FILE-CHMOD-ERROR", errno, "the chmod(0%o) operation failed", mode);
        return -1;
    }
    return 0;
#endif
}

int qore_qf_private::checkAttributeChangePolicy(const char* what, ExceptionSink* xsink) const {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return 0;
    }
    // a policy that does not restrict the filesystem has nothing to check: also a file without a name is allowed then
    // (qore#8334)
    if (!smh->filesystemRestricts()) {
        return 0;
    }
    if (!filename.empty()) {
        // a name that derives from the process's current directory is named relative to it for code that is not
        // given host directories that it did not give itself (qore#7662)
        QoreHostDirBaseMessageScopeHelper msg_scope(cwd_base);
        if (!smh->checkFilesystemAccess(filename.c_str(), QSEC_WRITE, xsink)) {
            return -1;
        }
        // the file that the descriptor refers to is changed, which the name may no longer reach (a link that it was
        // opened through, a directory of its path renamed since): the policy must allow writing that file too
        return q_check_opened_file_policy(*smh.get(), fd, filename.c_str(), QSEC_WRITE, xsink);
    }
    if (unnamed) {
        // the file may have been linked through another object that shares the descriptor (File::redirect()): the
        // object does not know the name, so the rule of an unnamed file no longer applies to it
        struct stat sbuf;
        if (fstat(fd, &sbuf)) {
            qore_raise_access_refusal_errno(xsink, QoreAccessKind::Filesystem, errno, "cannot %s the file: its "
                "status cannot be read", what);
            return -1;
        }
        if (!sbuf.st_nlink) {
            // an unnamed file has no name yet: it may be changed by code that could link it, as it gets its name
            // with the attributes that it has then
            std::string action = std::string(what) + " the unnamed file";
            return checkUnnamedPolicy(*smh.get(), action.c_str(), xsink);
        }
    }
    // a file without a name that the policy can check (a standard stream, also one that another file was redirected
    // to, or a pipe) is outside the policy
    qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
        "cannot %s the file: it has no name that the security policy "
        "can be applied to", what);
    return -1;
}

#ifdef QORE_HAVE_UNNAMED_FILES
//! true if the error of an open with O_TMPFILE means that the system or the file system cannot create unnamed files
/** EOPNOTSUPP (ENOTSUP): a file system without unnamed files (ex: NFS, FUSE file systems); EISDIR: a kernel before
    3.11, which does not know O_TMPFILE and opens the directory (O_DIRECTORY is part of the flag) for writing; EINVAL: a
    kernel or file system that refuses the flag
*/
static bool q_unnamed_file_unsupported(int err) {
    return err == EOPNOTSUPP || err == ENOTSUP || err == EISDIR || err == EINVAL;
}

//! true if the directory of a name relative to a directory descriptor does not exist (errno is kept)
static bool q_link_dir_missing(int dirfd, const char* name) {
    const char* p = strrchr(name, '/');
    if (!p) {
        // the name is in the directory of the descriptor, which exists
        return false;
    }
    int err = errno;
    std::string dir(name, p == name ? 1 : p - name);
    struct stat dbuf;
    bool missing = fstatat(dirfd, dir.c_str(), &dbuf, 0) && (errno == ENOENT || errno == ENOTDIR);
    errno = err;
    return missing;
}

//! the result of q_link_unnamed_fd() when the link needs a privilege and /proc cannot make it
#define Q_LINK_UNNAMED_NO_PROC -2
//! the result of q_link_unnamed_fd() when the link made through /proc does not name the file of the descriptor
#define Q_LINK_UNNAMED_NOT_LINKED -3

//! links the unnamed file of a descriptor to a name in a directory, which must not exist
/** linkat() with AT_EMPTY_PATH links the descriptor's file itself; it needs CAP_DAC_READ_SEARCH before Linux 6.10
    (ENOENT without it) and can be refused by a security module or a seccomp filter (EPERM).  The documented
    alternative for unprivileged code is used then: linkat() of the descriptor's /proc/self/fd link with
    AT_SYMLINK_FOLLOW, which reaches the file of the descriptor itself and not a path; it is used only if
    /proc/self/fd is procfs and its link reaches the descriptor's file (device and inode).  Neither form follows or
    replaces an entry at the name: an existing one (also a symbolic link) fails with EEXIST.

    @param fd the descriptor of the unnamed file
    @param sbuf the status of the descriptor's file
    @param dirfd the directory of the name (AT_FDCWD for the current directory)
    @param name the name in the directory

    @return 0 for OK, -1 for an error of the link (errno is set), Q_LINK_UNNAMED_NO_PROC, or
    Q_LINK_UNNAMED_NOT_LINKED
*/
static int q_link_unnamed_fd(int fd, const struct stat& sbuf, int dirfd, const char* name) {
    int dbg_mode = 0;
#ifdef DEBUG
    // test hook: 1 uses the /proc fallback, 3 also makes /proc unavailable
    dbg_mode = qore_dbg_file_unnamed_mode.load(std::memory_order_acquire);
#endif
    if (dbg_mode != 1 && dbg_mode != 3) {
        if (!linkat(fd, "", dirfd, name, AT_EMPTY_PATH)) {
            return 0;
        }
        if (errno != ENOENT && errno != EPERM) {
            return -1;
        }
    }
    char proc_path[64];
    snprintf(proc_path, sizeof proc_path, "/proc/self/fd/%d", fd);
    struct statfs sfs;
    struct stat pbuf;
    if (dbg_mode == 3 || statfs("/proc/self/fd", &sfs) || sfs.f_type != PROC_SUPER_MAGIC || stat(proc_path, &pbuf)
            || pbuf.st_dev != sbuf.st_dev || pbuf.st_ino != sbuf.st_ino) {
        // ENOENT is also the error of a target whose directory does not exist, which is an error of the target, not
        // a missing privilege
        if (q_link_dir_missing(dirfd, name)) {
            errno = ENOENT;
            return -1;
        }
        return Q_LINK_UNNAMED_NO_PROC;
    }
    if (linkat(AT_FDCWD, proc_path, dirfd, name, AT_SYMLINK_FOLLOW)) {
        return -1;
    }
    // the file of the descriptor has a name now
    struct stat abuf;
    if (fstat(fd, &abuf) || !abuf.st_nlink) {
        return Q_LINK_UNNAMED_NOT_LINKED;
    }
    return 0;
}
#endif

int qore_qf_private::openUnnamed(const char* dir, int flags, int mode, const QoreEncoding* cs,
        ExceptionSink* xsink) {
    if (!*dir) {
        xsink->raiseException("FILE-OPEN2-ERROR", "cannot create an unnamed file: no directory given");
        return -1;
    }
    if ((flags & ~QORE_OPEN_ACCESS_MODE) || ((flags & QORE_OPEN_ACCESS_MODE) != O_WRONLY
            && (flags & QORE_OPEN_ACCESS_MODE) != O_RDWR)) {
        xsink->raiseException("FILE-OPEN2-ERROR", "cannot create an unnamed file in '%s': the flags must be O_WRONLY "
            "or O_RDWR (got %d)", qore_msg_path(dir).c_str(), flags);
        return -1;
    }
    // the file is created in the directory and written (and read with O_RDWR)
    int access_mode = QSEC_CREATE | QSEC_WRITE | ((flags & QORE_OPEN_ACCESS_MODE) == O_RDWR ? QSEC_READ : 0);
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(dir, access_mode, xsink)) {
        return -1;
    }
#ifndef QORE_HAVE_UNNAMED_FILES
    (void)mode;
    (void)cs;
    xsink->raiseException("UNNAMED-FILE-UNSUPPORTED", "cannot create an unnamed file in '%s': the system does not "
        "support unnamed files (only Linux does)", qore_msg_path(dir).c_str());
    return -1;
#else
    // under a policy, the directory is opened relative to its pinned parent without following a link, so that the
    // file is created in the directory that the policy checked (qore#7518)
    QoreSandboxPinnedPath pin;
    int dirfd = AT_FDCWD;
    const char* name = dir;
    int oflags = O_TMPFILE | (flags & QORE_OPEN_ACCESS_MODE) | O_CLOEXEC;
    if (smh) {
        int rc = q_sandbox_pin_path(*smh.get(), dir, access_mode, false, pin, xsink);
        if (rc == -1) {
            return -1;
        }
        if (rc) {
            xsink->raiseErrnoException("FILE-OPEN2-ERROR", errno, "cannot create an unnamed file in '%s'",
                qore_msg_path(dir).c_str());
            return -1;
        }
        dirfd = pin.dirfd;
        name = pin.leaf.c_str();
        oflags |= O_NOFOLLOW;
    }

    AutoLocker al(m);
    if (checkNonBlock(xsink)) {
        return -1;
    }

    // the file that is open stays open until the unnamed file has been created: any refusal or error leaves it open
    int nfd;
#ifdef DEBUG
    // test hook: a file system without unnamed files
    if (qore_dbg_file_unnamed_mode.load(std::memory_order_acquire) == 2) {
        nfd = -1;
        errno = EOPNOTSUPP;
    } else
#endif
    do {
        nfd = openat(dirfd, name, oflags, mode);
    } while (nfd < 0 && errno == EINTR);
    if (nfd < 0) {
        int err = errno;
        struct stat lbuf;
        // the directory became a link after it was checked: the open does not follow it (ELOOP, or ENOTDIR, as
        // O_TMPFILE requires a directory)
        if (smh && (err == ELOOP || err == ENOTDIR) && !fstatat(dirfd, name, &lbuf, AT_SYMLINK_NOFOLLOW)
                && S_ISLNK(lbuf.st_mode)) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
                "Access to '%s' denied: the path changed while it was "
                "checked", qore_msg_path(dir).c_str());
        } else if (q_unnamed_file_unsupported(err)) {
            xsink->raiseException("UNNAMED-FILE-UNSUPPORTED", "cannot create an unnamed file in '%s': the system or "
                "its file system does not support unnamed files (%s)", qore_msg_path(dir).c_str(), strerror(err));
        } else {
            xsink->raiseErrnoException("FILE-OPEN2-ERROR", err, "cannot create an unnamed file in '%s'",
                qore_msg_path(dir).c_str());
        }
        return -1;
    }
    // a descriptor created for code that the standard-stream rule restricts never takes the number of a standard
    // descriptor that the process has closed (qore#8347); the duplicate shares the open file description, so the file
    // stays unnamed and can be linked through it
    nfd = moveFromStandardDescriptor(nfd);
    if (nfd < 0) {
        xsink->raiseErrnoException("FILE-OPEN2-ERROR", errno, "cannot create an unnamed file in '%s'",
            qore_msg_path(dir).c_str());
        return -1;
    }
    // the descriptor is closed unless the object takes it
    struct QoreUnnamedFdGuard {
        int fd;
        ~QoreUnnamedFdGuard() {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    } nfd_guard{nfd};
    // the file must be a regular file without a name, as a kernel that does not know O_TMPFILE could give something
    // else
    struct stat sbuf;
    if (fstat(nfd, &sbuf) || !S_ISREG(sbuf.st_mode) || sbuf.st_nlink) {
        xsink->raiseException("UNNAMED-FILE-UNSUPPORTED", "cannot create an unnamed file in '%s': the system did not "
            "create an unnamed file", qore_msg_path(dir).c_str());
        return -1;
    }

    close_intern();
    fd = nfd;
    nfd_guard.fd = -1;
    is_open = true;
    const QoreEncoding* enc = cs ? cs : charset;
    do_open_event_unlocked(dir, flags, mode, enc);
    unnamed = true;
    // the policy that governed the creation is checked again when the file is linked by code that a policy governs
    if (smh) {
        unnamed_policy = true;
        unnamed_dir = pin.canon;
    }
    // the file has no name until it is linked
    filename.clear();
    cwd_base.clear();
    if (cs) {
        charset = cs;
    }
    resetText();
    resetReadWait();
    do_opened_event_unlocked(dir, flags, mode, enc);
    return 0;
#endif
}

int qore_qf_private::checkUnnamedPolicy(QoreSandboxManager& smgr, const char* what,
        ExceptionSink* xsink) const {
    assert(unnamed);
    // code that no policy governed created the file: the policy cannot be applied to it
    if (!unnamed_policy) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, "cannot %s: the file was created by code that no "
            "filesystem policy governed, so the security policy cannot be applied to it", what);
        return -1;
    }
    ExceptionSink xsink2;
    QoreAccessProbe probe(xsink2);
    if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(smgr, unnamed_dir.c_str(), unnamed_dir.c_str(),
            QSEC_CREATE | QSEC_WRITE, q_procfs_fd(fd), &xsink2)) {
        // only a denial is replaced; any other error (ex: a pending thread cancellation) is raised as it is
        QoreValue err = xsink2.getExceptionErr();
        QoreStringDataHelper err_str(err);
        if (!err_str || strcmp(err_str.c_str(), "FILESYSTEM-ACCESS-DENIED")) {
            xsink->assimilate(xsink2);
            return -1;
        }
        xsink2.clear();
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "cannot %s: the security policy does not allow creating "
            "and writing files in the directory that the file was created in", what);
        return -1;
    }
    return 0;
}

int qore_qf_private::linkUnnamed(const char* path, ExceptionSink* xsink) {
    if (!*path) {
        xsink->raiseException("FILE-LINK-ERROR", "cannot link the unnamed file: no path given");
        return -1;
    }
    AutoLocker al(m);
    if (checkNonBlock(xsink)) {
        return -1;
    }
    if (!is_open) {
        xsink->raiseException("FILE-LINK-ERROR", "cannot link the file to '%s': the file has not been opened",
            qore_msg_path(path).c_str());
        return -1;
    }
    if (!unnamed) {
        xsink->raiseException("FILE-LINK-ERROR", "cannot link the file to '%s': it is not an unnamed file opened "
            "with File::openUnnamed() that has not been linked yet", qore_msg_path(path).c_str());
        return -1;
    }
#ifndef QORE_HAVE_UNNAMED_FILES
    xsink->raiseException("UNNAMED-FILE-UNSUPPORTED", "cannot link the file to '%s': the system does not support "
        "unnamed files", qore_msg_path(path).c_str());
    return -1;
#else
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        xsink->raiseErrnoException("FILE-LINK-ERROR", errno, "cannot link the unnamed file to '%s'",
            qore_msg_path(path).c_str());
        return -1;
    }
    // only a file without a name is linked: a name of another file would give that file a name that the policy did
    // not check for it
    if (sbuf.st_nlink) {
        unnamed = false;
        xsink->raiseException("FILE-LINK-ERROR", "cannot link the file to '%s': it has a name already",
            qore_msg_path(path).c_str());
        return -1;
    }

    // the link creates a file at the path: under a policy, the path must allow creating and writing a file, and its
    // directory is pinned, so that the file is linked in the directory that the policy checked (qore#7518)
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    QoreSandboxPinnedPath pin;
    int dirfd = AT_FDCWD;
    const char* name = path;
    if (smh) {
        // the link makes the data of the file readable at the path with the access of the code that links it: an
        // unnamed file that code that no policy governed created, or that was created in a directory where the
        // linking code could not have created it, and that was lent to it (opened for writing only, its data cannot
        // be read through the object), is not linked
        {
            QoreStringMaker what("link the unnamed file to '%s'", qore_msg_path(path).c_str());
            if (checkUnnamedPolicy(*smh.get(), what.c_str(), xsink)) {
                return -1;
            }
        }
        // the file stays open through the object at its new path: a file that can be read through the object
        // needs read access at the path, as for an open of the path for reading and writing
        int fl = fcntl(fd, F_GETFL);
        if (fl == -1) {
            xsink->raiseErrnoException("FILE-LINK-ERROR", errno, "cannot link the unnamed file to '%s'",
                qore_msg_path(path).c_str());
            return -1;
        }
        int link_access = QSEC_CREATE | QSEC_WRITE | ((fl & QORE_OPEN_ACCESS_MODE) == O_WRONLY ? 0 : QSEC_READ);
        if (!smh->checkFilesystemAccess(path, link_access, xsink)) {
            return -1;
        }
        int rc = q_sandbox_pin_path(*smh.get(), path, link_access, true, pin, xsink);
        if (rc == -1) {
            return -1;
        }
        if (rc) {
            xsink->raiseErrnoException("FILE-LINK-ERROR", errno, "cannot link the unnamed file to '%s'",
                qore_msg_path(path).c_str());
            return -1;
        }
        dirfd = pin.dirfd;
        name = pin.leaf.c_str();
    }

    int rc = q_link_unnamed_fd(fd, sbuf, dirfd, name);
    if (rc) {
        int err = errno;
        if (rc == Q_LINK_UNNAMED_NO_PROC) {
            xsink->raiseException("UNNAMED-FILE-UNSUPPORTED", "cannot link the unnamed file to '%s': the system "
                "requires a privilege to link it by its descriptor, and /proc/self/fd is not available to link it",
                qore_msg_path(path).c_str());
        } else if (rc == Q_LINK_UNNAMED_NOT_LINKED) {
            xsink->raiseException("FILE-LINK-ERROR", "cannot link the unnamed file to '%s': the link made through "
                "/proc/self/fd did not give the file a name", qore_msg_path(path).c_str());
        } else if (err == EEXIST) {
            xsink->raiseException("PATH-EXISTS-ERROR", "cannot link the unnamed file to '%s': the target exists",
                qore_msg_path(path).c_str());
        } else if (err == EXDEV) {
            xsink->raiseErrnoException("FILE-LINK-ERROR", err, "cannot link the unnamed file to '%s': the target is "
                "on another file system than the directory that the file was created in", qore_msg_path(path).c_str());
        } else {
            xsink->raiseErrnoException("FILE-LINK-ERROR", err, "cannot link the unnamed file to '%s'",
                qore_msg_path(path).c_str());
        }
        return -1;
    }
    unnamed = false;
    filename = path;
    return 0;
#endif
}

#if 0
int QoreFile::preallocate(fstore_t &fs, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open) {
        xsink->raiseException("FILE-PREALLOCATE-ERROR", "the file has not been opened");
        return -1;
    }

    int rc = fcntl(priv->fd, F_PREALLOCATE, &fs);
    if (rc)
        xsink->raiseErrnoException("FILE-PREALLOCATE-ERROR", errno, "the call to fcntl(F_PREALLOCATE) failed (%d bytes allocated)", fs.fst_bytesalloc);

    return rc;
}
#endif

QoreStringNode* QoreFile::getFileName() const {
    AutoLocker al(priv->m);

    return priv->filename.empty() ? nullptr : new QoreStringNode(priv->filename.c_str());
}

std::string QoreFile::getFileNameStr() const {
    AutoLocker al(priv->m);

    return priv->filename;
}

int QoreFile::close() {
    AutoLocker al(priv->m);

    return priv->close_intern();
}

int QoreFile::close(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    return priv->close_intern();
}

void QoreFile::setEncoding(const QoreEncoding* cs) {
    AutoLocker al(priv->m);
    priv->charset = cs;
    // text in the new encoding starts in the initial shift state, and in the byte order of the encoding
    priv->resetText();
}

int QoreFile::setEncoding(const QoreEncoding* cs, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    priv->charset = cs;
    // text in the new encoding starts in the initial shift state, and in the byte order of the encoding
    priv->resetText();
    return 0;
}

const QoreEncoding *QoreFile::getEncoding() const {
    return priv->charset;
}

#ifndef HAVE_FSYNC
/* Emulate fsync on platforms which lack it, primarily Windows and
   cross-compilers like MinGW.

   This is derived from sqlite3 sources and is in the public domain.

   Written by Richard W.M. Jones <rjones.at.redhat.com>
*/
#ifdef _Q_WINDOWS
int fsync (int fd) {
    HANDLE h = (HANDLE) _get_osfhandle (fd);
    DWORD err;

    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }

    if (!FlushFileBuffers (h)) {
        /* Translate some Windows errors into rough approximations of Unix
        * errors.  MSDN is useless as usual - in this case it doesn't
        * document the full range of errors.
        */
        err = GetLastError();
        switch (err) {
        /* eg. Trying to fsync a tty. */
        case ERROR_INVALID_HANDLE:
            errno = EINVAL;
            break;

        default:
            errno = EIO;
        }
        return -1;
    }
    return 0;
}
#else // windows
#error no fsync() on this platform
#endif
#endif // HAVE_FSYNC

int QoreFile::sync() {
    AutoLocker al(priv->m);

    if (priv->is_open)
        return ::fsync(priv->fd);
    return -1;
}

int QoreFile::sync(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (priv->is_open) {
        return ::fsync(priv->fd);
    }
    return -1;
}

#ifdef DARWIN
bool qore_qf_private::classifyReadWait() const {
    assert(read_wait < 0);
    struct stat st;
    if (fstat(fd, &st)) {
        return false;
    }
    // a named pipe (an anonymous pipe has no device) or a socket: the reads of both go through soreceive(); see
    // read_wait
    read_wait = qore_stat_poll_misses_hangup(st) ? QFRW_NAMED_PIPE : (S_ISSOCK(st.st_mode) ? QFRW_SOCKET : 0);
    return read_wait;
}

int qore_qf_private::waitReadable(ExceptionSink* xsink) const {
    // the end that a read of another File of the pipe has returned is taken as this one's, as no wait reports it
    // (qore#8413)
    adoptFifoEndRead();
    if (fifo_end_read) {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0 && (flags & O_NONBLOCK)) {
            return 1;
        }
        if (xsink && qore_check_cancel(xsink, "file read")) {
            return -1;
        }
        return fifoEndReadReady();
    }
    // a nonblocking descriptor is read at once, as readData() reads it: its read cannot miss the end by sleeping
    // (read_wait), and returns the end of a named pipe that has no writer, which no wait reports once a read of
    // another descriptor has returned it, also when this file was opened after that (qore#8413); a read that finds no
    // data (EAGAIN) waits in read()
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0 && (flags & O_NONBLOCK)) {
        return 1;
    }
    // data that is there already, or the end of the input, is read without the cancellable wait
    int ready = qore_fd_readable_now(fd);
    if (ready) {
        return ready;
    }
    return waitFifoRegistered(xsink);
}

int qore_qf_private::waitFifoRegistered(ExceptionSink* xsink) const {
    while (true) {
        // a wait for a named pipe ends when a read of another File of the pipe returns its end (qore#8413)
        int notify_fd;
        int wrc = qore_fifo_wait_register(fd, fifo_since, notify_fd);
        if (wrc == QORE_FIFO_WAIT_ERROR) {
            return -1;
        }
        if (wrc == QORE_FIFO_WAIT_END) {
            adoptFifoEndRead();
            if (fifo_end_read) {
                return fifoEndReadReady();
            }
            // the end was forgotten meanwhile (a read returned data): the wait is registered again
            continue;
        }
        if (wrc != QORE_FIFO_WAIT_REGISTERED) {
            return qore_fd_wait_ready(fd, true, xsink, "file read") ? -1 : 1;
        }
        // the registration ends with the wait, also with an exception
        QoreFifoWaitHelper wait_helper(true);
#ifdef DEBUG
        qore_dbg_file_read_wait(fd);
#endif
        pollfd fds[2] = {{fd, POLLIN, 0}, {notify_fd, POLLIN, 0}};
        int rc;
        if (xsink) {
            rc = qore_quiescent_cancellable_poll(fds, 2, -1, xsink, "file read");
            if (rc == QORE_POLL_CANCELLED) {
                return -1;
            }
        } else {
            while ((rc = qore_poll_compat(fds, 2, -1)) < 0 && errno == EINTR) {
            }
        }
        if (rc < 0) {
            return -1;
        }
        if (fds[0].revents) {
            return 1;
        }
        // signalled: a read of another File of the pipe has returned its end
        adoptFifoEndRead();
        if (fifo_end_read) {
            return fifoEndReadReady();
        }
    }
}
#endif

void qore_file_ops::makeSpecialImpl(QoreFile* b, int sfd) {
    b->priv->is_open = true;
    b->priv->filename.clear();
    b->priv->charset = QCS_DEFAULT;
    b->priv->resetText();
    b->priv->special_file = true;
    b->priv->fd = sfd;
    if (sfd == STDIN_FILENO) {
        static QoreNeverDestroyedLocal<QoreFileLookahead> stdin_lookahead;
        b->priv->lookahead = &stdin_lookahead.get();
    }
    b->priv->resetReadWait();
}

void qore_file_ops::makeOwnedSpecialImpl(QoreFile* b, int fd) {
    qore_file_ops(b).makeSpecial(fd);
    b->priv->owned_special = true;
}

int q_canonical_path(const char* path, std::string& canon) {
    std::unique_ptr<char, decltype(&free)> real(realpath(path, nullptr), &free);
    if (!real) {
        return -1;
    }
    const char* p = real.get();
#ifndef _Q_WINDOWS
    while (p[0] == '/' && p[1] == '/') {
        ++p;
    }
#endif
    canon = p;
    return 0;
}

#ifdef HAVE_READLINK
int q_readlink(int dirfd, const char* path, std::string& target) {
    // far above the longest target that an operating system stores (PATH_MAX): a file system that gives more is not
    // read without a limit
    static constexpr size_t max_size = 1024 * 1024;
    target.clear();
    // a result that fills the buffer can be cut, also if the target had this length when its status was read, as the
    // link can be replaced meanwhile: only a result that is shorter than the buffer is whole
    std::string buf;
    for (size_t size = 512; size <= max_size; size *= 2) {
        buf.resize(size);
#ifdef _Q_WINDOWS
        ssize_t len = readlink(path, &buf[0], size);
#else
        ssize_t len = readlinkat(dirfd, path, &buf[0], size);
#endif
        if (len < 0) {
            return -1;
        }
        if (static_cast<size_t>(len) < size) {
            buf.resize(static_cast<size_t>(len));
            target.swap(buf);
            return 0;
        }
    }
    errno = ENAMETOOLONG;
    return -1;
}
#endif

int q_get_open_file_path(int fd, const struct stat& sbuf, const char* opened_path, std::string& canon) {
    canon.clear();
#ifdef _Q_WINDOWS
    return -1;
#else
    // the name is resolved only where the descriptor cannot be asked for its path
    bool by_name = false;
#if defined(F_GETPATH)
    {
        char buf[MAXPATHLEN];
        if (fcntl(fd, F_GETPATH, buf)) {
            // a pipe, a socket or a removed file has no path
            return -1;
        }
        canon = buf;
    }
#elif defined(__linux__)
    {
        char link[64];
        snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
        char buf[PATH_MAX];
        ssize_t len = readlink(link, buf, sizeof buf);
        if (len < 0) {
            // without procfs the descriptor cannot be asked
            if (errno != ENOENT) {
                return -1;
            }
            by_name = true;
        } else if (static_cast<size_t>(len) >= sizeof buf) {
            return -1;
        } else {
            // the target of an object without a path (ex: "pipe:[1234]") is not absolute
            canon.assign(buf, static_cast<size_t>(len));
            // an unnamed file (O_TMPFILE) that was linked keeps the name of its creation, marked as deleted, while it
            // has a name now: unless the path reaches the file (a file whose real name ends so, or any entry at that
            // name that reaches the same file), the name that it was linked to is resolved instead, and checked
            // against the file below
            static const char deleted[] = " (deleted)";
            static constexpr size_t deleted_len = sizeof deleted - 1;
            struct stat dbuf;
            if (sbuf.st_nlink && canon.size() > deleted_len
                    && !canon.compare(canon.size() - deleted_len, deleted_len, deleted)
                    && (stat(canon.c_str(), &dbuf) || dbuf.st_dev != sbuf.st_dev || dbuf.st_ino != sbuf.st_ino)) {
                canon.clear();
                by_name = true;
            }
        }
    }
#else
    by_name = true;
#endif
    if (by_name) {
        if (!opened_path) {
            return -1;
        }
        if (q_canonical_path(opened_path, canon)) {
            return -1;
        }
    }
    // a descriptor alias (/dev/fd/N) names another file, not one of its own
    if (canon.empty() || canon[0] != '/' || !canon.compare(0, 8, "/dev/fd/")) {
        return -1;
    }
    // the path must name the open file
    struct stat cbuf;
    if (stat(canon.c_str(), &cbuf) || cbuf.st_dev != sbuf.st_dev || cbuf.st_ino != sbuf.st_ino) {
        return -1;
    }
    return 0;
#endif
}

int q_check_opened_file_policy(QoreSandboxManager& sm, int fd, const char* name, int access_mode,
        ExceptionSink* xsink) {
#ifdef _Q_WINDOWS
    // a name on Windows reaches no other file than the one that the policy checked
    return 0;
#else
    struct stat sbuf;
    std::string canon;
    if (fstat(fd, &sbuf) || q_get_open_file_path(fd, sbuf, name, canon)) {
        // the messages name the file in the form for the code that they are built for (see canonicalize() in
        // QoreSandboxManager.cpp, qore#7507)
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, "Access to '%s' denied: the file opened cannot be "
            "identified by a path, so the security policy cannot be applied to it", qore_msg_path(name).c_str());
        return -1;
    }
    // the file opened answers whether it is on procfs: a file system that got to the path after the name was checked is
    // not found by the path alone (qore#9106)
    int procfs = q_procfs_fd(fd);
    // the name was checked before it was opened
    if (canon == name && !procfs) {
        return 0;
    }
    // errors name the file as given, not the file reached
    ExceptionSink xsink2;
    QoreAccessProbe probe(xsink2);
    QoreAccessDeciderHelper decider(sm);
    if (procfs ? !QoreSandboxComposition::checkCanonicalFilesystemAccess(sm, canon.c_str(), name, access_mode, procfs,
                &xsink2)
            : !sm.checkFilesystemAccess(canon.c_str(), access_mode, &xsink2)) {
        QoreValue err = xsink2.getExceptionErr();
        QoreStringDataHelper err_str(err);
        QoreString code(err_str ? err_str.c_str() : "FILESYSTEM-ACCESS-DENIED");
        xsink2.clear();
        static constexpr const char* fmt = "Access to '%s' denied: the file opened is not permitted by the security "
            "policy";
        // any other code is that of a check that could not be made
        if (!strcmp(code.c_str(), "FILESYSTEM-ACCESS-DENIED")) {
            qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, fmt, qore_msg_path(name).c_str());
        } else {
            xsink->raiseException(code.c_str(), fmt, qore_msg_path(name).c_str());
        }
        return -1;
    }
    return 0;
#endif
}

//! returns the QSEC_* access of an open() with the given flags
static int qore_open_access_mode(int flags) {
    int access_mode = 0;
    if ((flags & QORE_OPEN_ACCESS_MODE) == O_RDONLY) {
        access_mode = QSEC_READ;
    } else if ((flags & QORE_OPEN_ACCESS_MODE) == O_WRONLY) {
        access_mode = QSEC_WRITE;
    } else {
        // O_RDWR; also the access mode 3 (O_WRONLY|O_RDWR), which is not one that open(2) is given by the library
        // under a policy (openFdIntern() refuses it), but that must never be classified as needing less access than
        // it gets (qore#8865)
        access_mode = QSEC_READ | QSEC_WRITE;
    }
    // O_TRUNC changes the file also with O_RDONLY
    if (flags & O_TRUNC) {
        access_mode |= QSEC_WRITE;
    }
    if (flags & O_CREAT) {
        access_mode |= QSEC_CREATE;
    }
#ifdef O_TMPFILE
    // an unnamed file is created in the directory (qore#7518)
    if ((flags & O_TMPFILE) == O_TMPFILE) {
        access_mode |= QSEC_CREATE;
    }
#endif
    return access_mode;
}

int qore_qf_private::checkOpenAccess(const char* fn, int flags, ExceptionSink* xsink) {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return 0;
    }
    return smh->checkFilesystemAccess(fn, qore_open_access_mode(flags), xsink) ? 0 : -1;
}

//! truncates a file that was opened without O_TRUNC, as O_TRUNC would have, once the policy allowed it
/** A descriptor open for writing is truncated directly.  A descriptor open only for reading cannot be truncated: the
    file is opened for writing again by the path of the descriptor, which must still name the same file (its device
    and inode), so that a file put in its place meanwhile is never truncated.

    @return 0 for OK, -1 for an error (errno is set)
*/
static int truncate_open_file(int fd, int flags) {
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        return -1;
    }
    // as with O_TRUNC, only a regular file is truncated
    if (!S_ISREG(sbuf.st_mode)) {
        return 0;
    }
    if ((flags & QORE_OPEN_ACCESS_MODE) != O_RDONLY) {
        return ftruncate(fd, 0);
    }
#ifdef _Q_WINDOWS
    errno = EACCES;
    return -1;
#else
    std::string canon;
    if (q_get_open_file_path(fd, sbuf, nullptr, canon)) {
        errno = EACCES;
        return -1;
    }
    int wfd;
    do {
        wfd = qore_move_internal_descriptor(::open(canon.c_str(), O_WRONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
    } while (wfd < 0 && errno == EINTR);
    if (wfd < 0) {
        return -1;
    }
    ON_BLOCK_EXIT(::close, wfd);
    struct stat wbuf;
    if (fstat(wfd, &wbuf)) {
        return -1;
    }
    if (wbuf.st_dev != sbuf.st_dev || wbuf.st_ino != sbuf.st_ino) {
        errno = EACCES;
        return -1;
    }
    return ftruncate(wfd, 0);
#endif
}

#ifndef _Q_WINDOWS
int qore_qf_private::openPinned(QoreSandboxManager& sm, const char* fn, int oflags, int mode, int access_mode,
        ExceptionSink* xsink) {
    // a creation pins the directory of the entry, as does an open with O_NOFOLLOW, which does not follow a link as the
    // last component (a name that requires a directory then pins the directory); any other open pins the object that
    // the name reaches
    bool create = oflags & O_CREAT;
    bool nofollow = oflags & O_NOFOLLOW;
    QoreSandboxPinnedPath pin;
    ExceptionSink local_xsink;
    ExceptionSink* ex = xsink ? xsink : &local_xsink;
    // a descriptor alias (macOS) is opened by its name and checked by the file of the descriptor opened, as in
    // qore#7498: the open of an alias duplicates the descriptor, whose file the pin checked
    int rc = q_sandbox_pin_path(sm, fn, access_mode | QSEC_PIN_QUERY, create || nofollow, pin, ex,
        nofollow && !create);
    if (rc == -2 && create && errno == EINVAL) {
        // the creation of '.' or '..', which name directories
        errno = EISDIR;
    }
    if (!rc && create && !nofollow && !(oflags & O_EXCL) && !pin.alias && !pin.dir_required) {
        // an existing link as the last component of a creation without O_EXCL is followed, as without a policy:
        // the object that it reaches is pinned
        struct stat sbuf;
        if (!fstatat(pin.dirfd, pin.leaf.c_str(), &sbuf, AT_SYMLINK_NOFOLLOW) && S_ISLNK(sbuf.st_mode)) {
            QoreSandboxPinnedPath opin;
            rc = q_sandbox_pin_path(sm, fn, access_mode | QSEC_PIN_QUERY, false, opin, ex);
            if (!rc) {
                std::swap(pin.dirfd, opin.dirfd);
                pin.leaf.swap(opin.leaf);
                pin.canon.swap(opin.canon);
                pin.alias = opin.alias;
            }
        }
    }
    if (rc == -1) {
        if (!xsink) {
            local_xsink.clear();
            errno = EACCES;
        }
        return -2;
    }
    if (rc) {
        // the error of the open, as without a policy
        return -1;
    }
    int nfd;
    if (pin.alias) {
        nfd = qore_cancellable_openat(AT_FDCWD, fn, oflags, mode, xsink, "file open");
        return nfd == QORE_OPEN_CANCELLED ? -2 : nfd;
    }
    // a name that requires a directory, pinned as the object, is opened as a directory: an object replaced by another
    // file after it was checked is not opened
    int dflags = 0;
#ifdef O_DIRECTORY
    if (pin.dir_required && !create && pin.leaf.back() != '/') {
        dflags = O_DIRECTORY;
    }
#endif
    nfd = qore_cancellable_openat(pin.dirfd, pin.leaf.c_str(), oflags | dflags | O_NOFOLLOW, mode, xsink,
        "file open");
    if (nfd == QORE_OPEN_CANCELLED) {
        return -2;
    }
    if (nfd < 0 && errno == ELOOP && nofollow) {
        // the error of an open with O_NOFOLLOW of a link, as without a policy
        return -1;
    }
    if (nfd < 0 && errno == ELOOP) {
        // the file became a link after it was checked
        // also without a sink: the refusal is counted
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem,
            "Access to '%s' denied: the path changed while it was checked", qore_msg_path(fn).c_str());
        if (!xsink) {
            errno = EACCES;
        }
        return -2;
    }
    return nfd;
}
#endif

bool qore_qf_private::callerRestrictedForStandardStreams() {
    return !qore_process_wide_registration_of_allowed(nullptr, 0);
}

int qore_qf_private::checkStandardStreamRedirect(ExceptionSink* xsink) {
    return qore_check_system_object_change("File::redirect", xsink, true);
}

int qore_file_redirect_guarded(QoreFile& f, QoreFile& target, const QoreObject& self_obj,
        const QoreObject& target_obj, ExceptionSink* xsink) {
    // the standard I/O objects, which no sandbox creates, are left to the standard-stream rule (qore#8338, qore#8356)
    return qore_qf_private::get(f)->redirect(*qore_qf_private::get(target), xsink, true,
        self_obj.isSystemObject() ? nullptr : &self_obj, target_obj.isSystemObject() ? nullptr : &target_obj);
}

int qore_qf_private::moveFromStandardDescriptor(int fd) {
#ifdef _Q_WINDOWS
    return fd;
#else
    // one comparison: a negative number is above 2 as unsigned
    if (static_cast<unsigned>(fd) > 2u) {
        return fd;
    }
    // a File of code that the rule allows keeps the lowest free descriptor also with a sandbox active: such a File on
    // a standard number is the host's (lent Files with a standard descriptor are refused to restricted code)
    return qore_move_from_standard_descriptor_intern(fd, false);
#endif
}

std::atomic<bool> qore_standard_descriptors_reserved{false};

#ifdef DEBUG
//! the moves of standard descriptors made in this thread since the last call of qore_dbg_std_move_take() (qore#8540)
static thread_local QoreDbgStdMoveRecord qore_dbg_std_move_record;

std::atomic<unsigned> qore_dbg_std_move_counts[3] = {{0}, {0}, {0}};

std::atomic<bool> qore_dbg_std_heal_off{false};

QoreDbgStdMoveRecord qore_dbg_std_move_take() {
    QoreDbgStdMoveRecord rv = qore_dbg_std_move_record;
    qore_dbg_std_move_record = QoreDbgStdMoveRecord();
    return rv;
}
#endif

#ifndef _Q_WINDOWS
//! puts the null device on standard descriptor \a fd, which the caller holds and no longer needs (qore#8540)
/** Once a sandbox was activated, a closed standard descriptor gets the null device, as the activation does
    (qore_refill_standard_descriptors()); this covers a standard descriptor that became free after the activation (one
    that another thread held across it and closed afterwards, or one that native code closed).  The number is the
    caller's until it is released, so dup2() cannot replace another thread's descriptor there.  The null device is
    opened at the lowest free number, which may be another closed standard descriptor: it then stays there as well,
    inherited by the programs that the process starts, as a reopened standard descriptor is (or close-on-exec if that
    flag cannot be cleared, so that the number stays taken).

    @return 0 if \a fd now refers to the null device; -1 if not (the caller then closes it)
*/
static int q_std_heal(int fd) {
#ifdef DEBUG
    // test hook: the number is closed instead
    if (qore_dbg_std_heal_off.load(std::memory_order_relaxed)) {
        return -1;
    }
#endif
    int null_fd;
    do {
        null_fd = ::open("/dev/null", O_RDWR | O_CLOEXEC);
    } while (null_fd < 0 && errno == EINTR);
    if (null_fd < 0) {
        return -1;
    }
    int rc;
    do {
        // the result is not close-on-exec: a standard descriptor is inherited
        rc = dup2(null_fd, fd);
    } while (rc < 0 && errno == EINTR);
    if (null_fd > 2) {
        ::close(null_fd);
    } else {
        // the null device took another closed standard descriptor, which it keeps
        int fl = fcntl(null_fd, F_GETFD);
        if (fl >= 0) {
            fcntl(null_fd, F_SETFD, fl & ~FD_CLOEXEC);
        }
    }
    return rc < 0 ? -1 : 0;
}
#endif

#ifndef _Q_WINDOWS
//! duplicates a descriptor numbered 0, 1 or 2 above 2 (close-on-exec) and releases the standard number (qore#8533,
//! qore#8540)
/** @return the duplicate, or -1 with errno set and \a fd closed (fails closed)
*/
static int q_std_move_dup(int fd) {
    assert(fd >= 0 && fd <= 2);
    int nfd = -1;
#ifdef F_DUPFD_CLOEXEC
    nfd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    if (nfd < 0 && errno == EINVAL)
#endif
    {
        // a system without F_DUPFD_CLOEXEC
        nfd = fcntl(fd, F_DUPFD, 3);
        if (nfd >= 0 && fcntl(nfd, F_SETFD, FD_CLOEXEC) < 0) {
            int err = errno;
            ::close(nfd);
            errno = err;
            nfd = -1;
        }
    }
    int err = errno;
#ifdef DEBUG
    ++qore_dbg_std_move_record.count;
    qore_dbg_std_move_record.from = fd;
    qore_dbg_std_move_record.to = nfd;
    qore_dbg_std_move_counts[fd].fetch_add(1, std::memory_order_relaxed);
#endif
    // the standard number is closed, or, once a sandbox was activated, given the null device (qore#8540); a
    // descriptor that could not be duplicated is closed: the creation fails closed
    if (nfd < 0 || !qore_standard_descriptors_reserved.load(std::memory_order_acquire) || q_std_heal(fd)) {
        ::close(fd);
    }
    if (nfd < 0) {
        errno = err;
    }
    return nfd;
}
#endif

int q_move_from_standard_descriptor_intern(int fd) {
#ifdef _Q_WINDOWS
    return fd;
#else
    // a descriptor above 2 or a negative number is returned as it is
    if (static_cast<unsigned>(fd) > 2u) {
        return fd;
    }
    return q_std_move_dup(fd);
#endif
}

#ifndef _Q_WINDOWS
#ifdef DEBUG
//! debug builds: true to create pipes as a system without pipe2() does (qore#8540 fu1)
std::atomic<bool> qore_dbg_pipe2_fallback{false};
std::atomic<void (*)(const int* fds)> qore_dbg_cloexec_window_hook{nullptr};
std::atomic<void (*)(bool waiting)> qore_dbg_cloexec_window_wait_hook{nullptr};
std::atomic<void (*)()> qore_dbg_cloexec_window_rdlock_wait_hook{nullptr};
std::atomic<void (*)(int keep_fd)> qore_dbg_cloexec_keep_close_hook{nullptr};
std::atomic<bool> qore_dbg_sock_cloexec_fallback{false};
#endif

namespace {
//! the close-on-exec window of the pipes (qore#8595): see QoreCloexecWindowSpawnHelper and QFLR_CLOEXEC_WINDOW
/** A POSIX read-write lock with static initialization: nothing is allocated, and it is never destroyed (it can be used
    while the static objects of the process are destroyed)
*/
pthread_rwlock_t qore_cloexec_window = PTHREAD_RWLOCK_INITIALIZER;
static_assert(std::is_trivially_destructible_v<pthread_rwlock_t>);

//! takes the window exclusively; called by fork() (the fork handler) and the library's program starts
void q_cloexec_window_lock_exclusive() noexcept {
#ifdef DEBUG
    if (!pthread_rwlock_trywrlock(&qore_cloexec_window)) {
        return;
    }
    void (*hook)(bool) = qore_dbg_cloexec_window_wait_hook.load(std::memory_order_acquire);
    if (hook) {
        hook(true);
    }
#endif
    // fails only for a thread that holds the window itself, which no caller does
    pthread_rwlock_wrlock(&qore_cloexec_window);
#ifdef DEBUG
    if (hook) {
        hook(false);
    }
#endif
}

//! the fork handler of the window: fork() waits until no pipe is in its window, so that the child never has the end of
//! a pipe that is not close-on-exec yet
class QoreCloexecWindowForkHandler : public QoreForkHandler {
public:
    QoreCloexecWindowForkHandler() : QoreForkHandler(QFLR_CLOEXEC_WINDOW, "cloexec_window") {
    }

    void prepare() noexcept override {
        q_cloexec_window_lock_exclusive();
    }

    void parent() noexcept override {
        pthread_rwlock_unlock(&qore_cloexec_window);
    }

    void child() noexcept override {
#ifdef QORE_FORK_TSAN
        // ThreadSanitizer copies its model of the close-on-exec window lock into the child, where the forking thread
        // holds it exclusively (the hold of prepare()), and does not see the lock being reset below; the thread does
        // hold it there, so it releases it, which brings the model to the state of the lock that the reset gives
        (void)pthread_rwlock_unlock(&qore_cloexec_window);
#endif
        // reset to the static initializer directly: if another thread was waiting for the lock shared at fork(),
        // macOS refuses pthread_rwlock_destroy() and pthread_rwlock_init() with EBUSY and the child's next fork()
        // hangs forever (qore#10038)
        static const pthread_rwlock_t unlocked = PTHREAD_RWLOCK_INITIALIZER;
        qore_cloexec_window = unlocked;
    }
};

// never destroyed: it stays registered while the static objects of the process are destroyed, as the other fork
// handlers of the library do, and the window it holds is a statically initialized lock that is never destroyed either
QoreNeverDestroyed<QoreCloexecWindowForkHandler> qore_cloexec_window_fork_handler;
}

QoreCloexecWindowSpawnHelper::QoreCloexecWindowSpawnHelper() noexcept {
    q_cloexec_window_lock_exclusive();
}

QoreCloexecWindowSpawnHelper::~QoreCloexecWindowSpawnHelper() noexcept {
    pthread_rwlock_unlock(&qore_cloexec_window);
}

//! creates a pipe and then makes its ends close-on-exec (and non-blocking), for a system without pipe2()
/** The window between pipe() and fcntl() is held shared (qore#8595): fork() and the library's own program starts wait
    for it, so that no program that they start inherits an end.  A leaf: nothing is allocated, no exception is raised
    and no other lock is taken while it is held, and its holder waits for nothing.
*/
static int q_pipe_cloexec_fallback(int (&fds)[2], bool nonblock) {
#ifdef DEBUG
    int lrc = pthread_rwlock_tryrdlock(&qore_cloexec_window);
    if (lrc == EBUSY) {
        if (void (*hook)() = qore_dbg_cloexec_window_rdlock_wait_hook.load(std::memory_order_acquire)) {
            hook();
        }
        lrc = pthread_rwlock_rdlock(&qore_cloexec_window);
    }
#else
    int lrc = pthread_rwlock_rdlock(&qore_cloexec_window);
#endif
    if (lrc) {
        // EAGAIN: too many shared holders; no pipe is created
        errno = lrc;
        return -1;
    }
    int rc = 0;
    if (pipe(fds)) {
        rc = -1;
    } else {
#ifdef DEBUG
        if (void (*hook)(const int*) = qore_dbg_cloexec_window_hook.load(std::memory_order_acquire)) {
            hook(fds);
        }
#endif
        for (int fd : fds) {
            int fl;
            if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0
                || (nonblock && ((fl = fcntl(fd, F_GETFL)) < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0))) {
                int err = errno;
                ::close(fds[0]);
                ::close(fds[1]);
                errno = err;
                rc = -1;
                break;
            }
        }
    }
    int err = errno;
    pthread_rwlock_unlock(&qore_cloexec_window);
    errno = err;
    return rc;
}

//! makes a descriptor just created close-on-exec; returns it, or -1 with errno set and the descriptor closed
//! (the window is held)
static int q_cloexec_fallback_finish(int fd) {
#ifdef DEBUG
    if (void (*hook)(const int*) = qore_dbg_cloexec_window_hook.load(std::memory_order_acquire)) {
        const int fds[2] = {fd, -1};
        hook(fds);
    }
#endif
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        int err = errno;
        ::close(fd);
        errno = err;
        return -1;
    }
    return fd;
}

//! creates a descriptor with \a create and makes it close-on-exec, holding the close-on-exec window shared in between
//! (qore#8844), as q_pipe_cloexec_fallback() does for a pipe; returns it, or -1 with errno set and nothing open
/** A leaf: nothing is allocated, no exception is raised and no other lock is taken while the window is held, and
    \a create must not wait (a socket() call, or an accept() on a non-blocking socket)
*/
template <typename T>
static int q_cloexec_window_create(T create) {
    int lrc = pthread_rwlock_rdlock(&qore_cloexec_window);
    if (lrc) {
        // EAGAIN: too many shared holders; nothing is created
        errno = lrc;
        return -1;
    }
    int fd = create();
    if (fd >= 0) {
        fd = q_cloexec_fallback_finish(fd);
    }
    int err = errno;
    pthread_rwlock_unlock(&qore_cloexec_window);
    errno = err;
    return fd;
}

int qore_socket_cloexec_fallback(int family, int type, int protocol) {
    return q_cloexec_window_create([family, type, protocol] () { return ::socket(family, type, protocol); });
}

int qore_accept_cloexec_fallback(int fd, struct sockaddr* addr, socklen_t* size) {
    // the window must never be held while accept() waits for a connection, which fork() would wait for: the library
    // accepts only on non-blocking sockets (OptionalNonBlockingHelper, qore_socket_hold_port_by_connection()), and a
    // blocking socket is refused in every build, before the window is taken.
    // Note: F_GETFL and accept() are two separate calls; a process that already shares this open file description
    // could clear O_NONBLOCK between them (TOCTOU), which can only delay this process's own forks and cannot bypass
    // close-on-exec (qore#8844).
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0) {
        return -1;
    }
    if (!(fl & O_NONBLOCK)) {
        errno = EINVAL;
        return -1;
    }
    return q_cloexec_window_create([fd, addr, size] () { return ::accept(fd, addr, size); });
}

//! returns a close-on-exec reference to the open file description of \a fd, off the standard descriptor numbers, or -1
//! with errno set (\c EBADF: \a fd is not open); called with the close-on-exec window held, as F_DUPFD and fcntl()
//! are two calls on a system without \c F_DUPFD_CLOEXEC
static int q_dup2_keep_target(int fd) {
    int nfd;
#ifdef F_DUPFD_CLOEXEC
    while ((nfd = ::fcntl(fd, F_DUPFD_CLOEXEC, 3)) < 0 && errno == EINTR) {
    }
    if (nfd >= 0 || errno != EINVAL) {
        return nfd;
    }
#endif
    // a system without F_DUPFD_CLOEXEC
    while ((nfd = ::fcntl(fd, F_DUPFD, 3)) < 0 && errno == EINTR) {
    }
    if (nfd >= 0 && ::fcntl(nfd, F_SETFD, FD_CLOEXEC) < 0) {
        int err = errno;
        ::close(nfd);
        errno = err;
        nfd = -1;
    }
    return nfd;
}

int qore_dup2_cloexec(int fd, int target) {
    int rc;
#ifdef __linux__
#ifdef DEBUG
    if (!qore_dbg_sock_cloexec_fallback.load(std::memory_order_relaxed))
#endif
    {
        while ((rc = ::dup3(fd, target, O_CLOEXEC)) < 0 && errno == EINTR) {
        }
        return rc;
    }
#endif
    int lrc = pthread_rwlock_rdlock(&qore_cloexec_window);
    if (lrc) {
        // EAGAIN: too many shared holders; nothing is changed
        errno = lrc;
        return -1;
    }
    // the open file description that \a target refers to keeps a reference until the window is released, so that
    // dup2() never makes its final close (which can wait: a flush to an unreachable NFS server, the output of a
    // terminal under flow control) while fork() and the library's program starts wait for the window; the reference
    // is closed after the window is released
    int keep = -1;
    if (fd != target) {
        keep = q_dup2_keep_target(target);
        if (keep < 0 && errno != EBADF) {
            // no reference can be taken (EMFILE, for example): nothing is changed
            int err = errno;
            pthread_rwlock_unlock(&qore_cloexec_window);
            errno = err;
            return -1;
        }
    }
    while ((rc = ::dup2(fd, target)) < 0 && errno == EINTR) {
    }
    if (rc >= 0) {
#ifdef DEBUG
        if (void (*hook)(const int*) = qore_dbg_cloexec_window_hook.load(std::memory_order_acquire)) {
            const int fds[2] = {target, -1};
            hook(fds);
        }
#endif
        if (::fcntl(target, F_SETFD, FD_CLOEXEC) < 0) {
            // target refers to the file of fd now, without the flag; the number is the caller's, so it is not closed
            rc = -1;
        }
    }
    int err = errno;
    pthread_rwlock_unlock(&qore_cloexec_window);
    if (keep >= 0) {
#ifdef DEBUG
        if (void (*hook)(int) = qore_dbg_cloexec_keep_close_hook.load(std::memory_order_acquire)) {
            hook(keep);
        }
#endif
        // the final close of the description that target referred to, if it is the last reference, outside the window
        ::close(keep);
    }
    errno = err;
    return rc;
}

#ifdef DEBUG
bool qore_dbg_cloexec_window_is_unlocked() {
    if (!pthread_rwlock_trywrlock(&qore_cloexec_window)) {
        pthread_rwlock_unlock(&qore_cloexec_window);
        return true;
    }
    return false;
}
#endif

//! creates a pipe whose ends are close-on-exec (and non-blocking) when they are created, if the running system has
//! pipe2(); returns 1 if it has not (nothing is created then), else 0 or -1 (errno set) as pipe2() does
/** The configure check finds pipe2() in the C library of the build host, which is not the system that the library
    runs on: on macOS, pipe2() exists from macOS 27, and the SDK declares it available from then, so a library built
    with an SDK that has it and a lower deployment target references it weakly, and must check at run time that the
    system has it before calling it (qore#8540)
*/
static int q_pipe2_cloexec(int (&fds)[2], bool nonblock) {
#ifdef DEBUG
    if (qore_dbg_pipe2_fallback.load(std::memory_order_relaxed)) {
        return 1;
    }
#endif
#ifdef HAVE_PIPE2
#if defined(DARWIN)
#if defined(__clang__)
    if (__builtin_available(macOS 27.0, *)) {
        return pipe2(fds, O_CLOEXEC | (nonblock ? O_NONBLOCK : 0)) ? -1 : 0;
    }
#endif
    return 1;
#else
    return pipe2(fds, O_CLOEXEC | (nonblock ? O_NONBLOCK : 0)) ? -1 : 0;
#endif
#else
    return 1;
#endif
}

//! creates a pipe whose ends are close-on-exec (and non-blocking), with pipe2() where the running system has it, else
//! within the close-on-exec window (qore#8567, qore#8595, qore#8641); returns 0, or -1 with errno set and nothing open
static int q_pipe_cloexec_create(int (&fds)[2], bool nonblock) {
    int rc = q_pipe2_cloexec(fds, nonblock);
    if (rc > 0) {
        rc = q_pipe_cloexec_fallback(fds, nonblock);
    }
    return rc ? -1 : 0;
}

int q_pipe_cloexec(int fds[2]) {
    int p[2];
    if (q_pipe_cloexec_create(p, false)) {
        return -1;
    }
    fds[0] = p[0];
    fds[1] = p[1];
    return 0;
}

int qore_pipe_cloexec(int (&fds)[2], bool nonblock) {
    if (q_pipe_cloexec_create(fds, nonblock)) {
        return -1;
    }
    // the ends are the library's own: never on a standard descriptor number (qore#8540)
    for (int i = 0; i < 2; ++i) {
        int nfd = qore_move_internal_descriptor(fds[i]);
        if (nfd < 0) {
            int err = errno;
            // the end that failed is closed already
            ::close(fds[1 - i]);
            errno = err;
            return -1;
        }
        fds[i] = nfd;
    }
    return 0;
}

//! makes both ends of a socket pair close-on-exec and non-blocking, holding the close-on-exec window shared while
//! the pair is created and its flags are set (qore#8844, qore#9151); returns 0, or -1 with errno set and nothing open
/** A leaf: nothing is allocated, no exception is raised and no other lock is taken while the window is held */
static int q_socketpair_cloexec_fallback(int (&fds)[2]) {
    int lrc = pthread_rwlock_rdlock(&qore_cloexec_window);
    if (lrc) {
        // EAGAIN: too many shared holders; nothing is created
        errno = lrc;
        return -1;
    }
    int rc = ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
    if (!rc) {
#ifdef DEBUG
        if (void (*hook)(const int*) = qore_dbg_cloexec_window_hook.load(std::memory_order_acquire)) {
            hook(fds);
        }
#endif
        for (int i = 0; i < 2; ++i) {
            int fl = fcntl(fds[i], F_GETFL, 0);
            if (fcntl(fds[i], F_SETFD, FD_CLOEXEC) < 0 || fl < 0 || fcntl(fds[i], F_SETFL, fl | O_NONBLOCK) < 0) {
                int err = errno;
                ::close(fds[0]);
                ::close(fds[1]);
                errno = err;
                rc = -1;
                break;
            }
        }
    }
    int err = errno;
    pthread_rwlock_unlock(&qore_cloexec_window);
    errno = err;
    return rc;
}

int qore_socketpair_cloexec_nonblock(int (&fds)[2]) {
    int rc = -1;
#if defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
    bool fallback = false;
#ifdef DEBUG
    fallback = qore_dbg_sock_cloexec_fallback.load(std::memory_order_relaxed);
#endif
    if (!fallback) {
        rc = ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, fds);
        // a kernel without SOCK_CLOEXEC / SOCK_NONBLOCK
        if (rc && errno != EINVAL) {
            return -1;
        }
    }
    if (rc)
#endif
    {
        rc = q_socketpair_cloexec_fallback(fds);
        if (rc) {
            return -1;
        }
    }
    // the ends are given to Qore code: never on a standard descriptor number (qore#8540)
    for (int i = 0; i < 2; ++i) {
        int nfd = qore_move_from_standard_descriptor(fds[i]);
        if (nfd < 0) {
            int err = errno;
            // the end that failed is closed already
            ::close(fds[1 - i]);
            errno = err;
            return -1;
        }
        fds[i] = nfd;
    }
    return 0;
}
#endif

#ifdef _Q_WINDOWS
int qore_socketpair_cloexec_nonblock(int (&fds)[2]) {
    // a socket pair of connected stream sockets is not available on Windows (qore#9151)
    fds[0] = fds[1] = -1;
    errno = ENOTSUP;
    return -1;
}
#endif

#ifndef _Q_WINDOWS
int qore_open_internal(const char* path, int flags, int mode) {
    return qore_move_internal_descriptor(qore_cancellable_openat(AT_FDCWD, path, flags, mode, nullptr));
}
#endif

FILE* qore_fopen_internal(const char* path, const char* mode) {
#ifdef _Q_WINDOWS
    return fopen(path, mode);
#else
    int flags;
    switch (*mode) {
        case 'r': flags = O_RDONLY; break;
        case 'w': flags = O_WRONLY | O_CREAT | O_TRUNC; break;
        default:
            errno = EINVAL;
            return nullptr;
    }
    int fd = qore_open_internal(path, flags);
    if (fd < 0) {
        return nullptr;
    }
    // the stream's mode without "e", which fdopen() does not need: the descriptor is close-on-exec already
    FILE* f = fdopen(fd, *mode == 'r' ? "r" : "w");
    if (!f) {
        int err = errno;
        ::close(fd);
        errno = err;
    }
    return f;
#endif
}

DIR* qore_opendir_internal(const char* path) {
#ifdef _Q_WINDOWS
    return opendir(path);
#else
    int fd = qore_open_internal(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        return nullptr;
    }
    DIR* d = fdopendir(fd);
    if (!d) {
        int err = errno;
        ::close(fd);
        errno = err;
    }
    return d;
#endif
}

bool qore_read_stream_internal(FILE* f, std::string& contents) {
    contents.clear();
    char buf[8192];
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n) {
            contents.append(buf, n);
        }
        if (n < sizeof(buf)) {
            return !ferror(f);
        }
    }
}

bool qore_read_file_internal(const char* path, std::string& contents) {
    contents.clear();
    std::unique_ptr<FILE, int (*)(FILE*)> f(qore_fopen_internal(path, "rb"), fclose);
    if (!f) {
        return false;
    }
    return qore_read_stream_internal(f.get(), contents);
}

int qore_move_from_standard_descriptor_intern(int fd, bool reserved) {
#ifdef _Q_WINDOWS
    return fd;
#else
    assert(fd >= 0 && fd <= 2);
    if (!reserved || !qore_standard_descriptors_reserved.load(std::memory_order_acquire)) {
        bool restricted;
        try {
            restricted = qore_qf_private::callerRestrictedForStandardStreams();
        } catch (...) {
            // fails closed
            restricted = true;
        }
        if (!restricted) {
            return fd;
        }
    }
    return q_std_move_dup(fd);
#endif
}

#ifdef DEBUG
//! the plan of faults and concurrent changes that qore_refill_standard_descriptors() meets in this thread (qore#8347)
static thread_local QoreDbgStandardRefillPlan* qore_dbg_standard_refill_plan = nullptr;

QoreDbgStandardRefillPlan* qore_dbg_set_standard_refill_plan(QoreDbgStandardRefillPlan* plan) {
    QoreDbgStandardRefillPlan* old = qore_dbg_standard_refill_plan;
    qore_dbg_standard_refill_plan = plan;
    return old;
}

//! the record of the last call of qore_refill_standard_descriptors() and its lock (qore#8533); never destroyed, as a
//! sandbox can be activated while the static objects of the process are destroyed (qore#8450)
static QoreNeverDestroyed<std::mutex> qore_dbg_standard_refill_record_lock_storage;
static std::mutex& qore_dbg_standard_refill_record_lock = qore_dbg_standard_refill_record_lock_storage.value;
static QoreNeverDestroyed<QoreDbgStandardRefillRecord> qore_dbg_standard_refill_record_storage;
static QoreDbgStandardRefillRecord& qore_dbg_standard_refill_record = qore_dbg_standard_refill_record_storage.value;

QoreDbgStandardRefillRecord qore_dbg_last_standard_refill() {
    std::lock_guard<std::mutex> lg(qore_dbg_standard_refill_record_lock);
    return qore_dbg_standard_refill_record;
}

namespace {
//! publishes the record of a call of qore_refill_standard_descriptors() when the call returns (qore#8533)
class DbgStandardRefillRecordHelper {
public:
    ~DbgStandardRefillRecordHelper() {
        std::lock_guard<std::mutex> lg(qore_dbg_standard_refill_record_lock);
        qore_dbg_standard_refill_record = rec;
    }

    //! records a descriptor found open, with the file that it refers to; a reopened one stays recorded as such
    /** A descriptor that cannot be identified was closed after its check by the thread that held it: it is recorded
        as gone, with no file, and never with the file of an earlier check, which another descriptor on the number
        referred to (qore#8593)
    */
    void open(int fd) {
        if (rec.state[fd] == QoreDbgStandardRefillRecord::Reopened) {
            return;
        }
        struct stat sbuf;
        if (identify(fd, sbuf)) {
            rec.state[fd] = QoreDbgStandardRefillRecord::Open;
            rec.dev[fd] = static_cast<int64>(sbuf.st_dev);
            rec.ino[fd] = static_cast<int64>(sbuf.st_ino);
        } else {
            set(fd, QoreDbgStandardRefillRecord::Gone);
        }
    }

    //! records a descriptor found closed; no file is recorded for it
    void closed(int fd) {
        set(fd, QoreDbgStandardRefillRecord::Closed);
    }

    //! records a descriptor reopened on the null device; no file is recorded for it
    void reopened(int fd) {
        set(fd, QoreDbgStandardRefillRecord::Reopened);
    }

    QoreDbgStandardRefillRecord rec;

private:
    //! sets the state of a descriptor with no file, also when an earlier check of the number recorded one, as the
    //! descriptors are checked again after a concurrent change (qore#8593)
    void set(int fd, QoreDbgStandardRefillRecord::State state) {
        rec.state[fd] = state;
        rec.dev[fd] = 0;
        rec.ino[fd] = 0;
    }

    //! fstat() of the descriptor, or the failure of the debug plan; returns true if the descriptor was identified
    static bool identify(int fd, struct stat& sbuf) {
        QoreDbgStandardRefillPlan* plan = qore_dbg_standard_refill_plan;
        if (plan && plan->record_gone_fd == fd) {
            if (plan->record_gone_skip > 0) {
                --plan->record_gone_skip;
            } else {
                plan->record_gone_fd = -1;
                return false;
            }
        }
        return !fstat(fd, &sbuf);
    }
};
}
#endif

#ifndef _Q_WINDOWS
namespace {
//! checks a descriptor for qore_refill_standard_descriptors(): fcntl(F_GETFD), or a fault of the debug plan
int q_refill_getfd(int fd) {
#ifdef DEBUG
    QoreDbgStandardRefillPlan* plan = qore_dbg_standard_refill_plan;
    if (plan && plan->getfd_eintr > 0) {
        --plan->getfd_eintr;
        errno = EINTR;
        return -1;
    }
#endif
    return fcntl(fd, F_GETFD);
}

//! simulates another thread that changes the descriptor table between the check of \a fd and the open (debug plan)
void q_refill_race(int fd) {
#ifdef DEBUG
    QoreDbgStandardRefillPlan* plan = qore_dbg_standard_refill_plan;
    if (!plan || plan->race_fd != fd || !plan->race_path) {
        return;
    }
    plan->race_fd = -1;
    plan->race_opened_fd = ::open(plan->race_path, O_RDONLY);
    for (int i = 0; i < 3; ++i) {
        if (plan->race_close_mask & (1 << i)) {
            ::close(i);
        }
    }
    for (int i = 0; i < plan->race_retake; ++i) {
        int rfd = ::open(plan->race_path, O_RDONLY);
        if (rfd >= 0 && rfd < 3) {
            plan->race_retaken_mask |= (1 << rfd);
        }
    }
#endif
}

//! opens the null device for qore_refill_standard_descriptors() (close-on-exec where the system can open it so), or
//! a fault of the debug plan
int q_refill_open() {
#ifdef DEBUG
    QoreDbgStandardRefillPlan* plan = qore_dbg_standard_refill_plan;
    if (plan && plan->open_fails) {
        errno = ENFILE;
        return -1;
    }
    if (plan && plan->open_eintr > 0) {
        --plan->open_eintr;
        errno = EINTR;
        return -1;
    }
#endif
#ifdef O_CLOEXEC
    return ::open("/dev/null", O_RDWR | O_CLOEXEC);
#else
    // a descriptor above 2 is closed at once (see qore_refill_standard_descriptors()), and one numbered 0-2 is a
    // standard descriptor, which is not close-on-exec: neither needs the flag
    return ::open("/dev/null", O_RDWR);
#endif
}

//! clears close-on-exec on a descriptor that the null device was reopened on, or a fault of the debug plan
int q_refill_clear_cloexec(int fd) {
#ifdef DEBUG
    QoreDbgStandardRefillPlan* plan = qore_dbg_standard_refill_plan;
    if (plan && plan->setfd_fails) {
        errno = EBADF;
        return -1;
    }
#endif
#ifdef O_CLOEXEC
    return fcntl(fd, F_SETFD, 0);
#else
    return 0;
#endif
}
}
#endif

int qore_refill_standard_descriptors(ExceptionSink* xsink) {
    assert(xsink);
#ifdef _Q_WINDOWS
    // POSIX only: Windows does not give a new descriptor the lowest free number in a way that the guard relies on (see
    // qore_qf_private::moveFromStandardDescriptor())
    return 0;
#else
    // see qore_ensure_standard_fds() in include/qore/intern/qore_stdio.h for startup, which uses dup2() as no other
    // thread runs then; here other threads may create descriptors, so a standard descriptor number is never given to
    // dup2(), which would close a descriptor that another thread may have taken
#ifdef DEBUG
    DbgStandardRefillRecordHelper record;
#endif
    for (int fd = 0; fd < 3; ++fd) {
        int flags;
        do {
            flags = q_refill_getfd(fd);
        } while (flags < 0 && errno == EINTR);
        if (flags >= 0) {
#ifdef DEBUG
            record.open(fd);
#endif
            continue;
        }
        if (errno != EBADF) {
            xsink->raiseErrnoException("SANDBOX-STANDARD-DESCRIPTOR-ERROR", errno, "cannot activate the sandbox: "
                "standard descriptor %d cannot be checked", fd);
            return -1;
        }
#ifdef DEBUG
        record.closed(fd);
#endif
        q_refill_race(fd);
        // an open takes the lowest free descriptor: fd, as the lower standard descriptors are open (checked or
        // reopened above), unless another thread changed the descriptor table meanwhile (handled below)
        int nfd;
        do {
            nfd = q_refill_open();
        } while (nfd < 0 && errno == EINTR);
        if (nfd < 0) {
            xsink->raiseErrnoException("SANDBOX-STANDARD-DESCRIPTOR-ERROR", errno, "cannot activate the sandbox: "
                "standard descriptor %d is closed and the null device cannot be opened on it", fd);
            return -1;
        }
        if (nfd > 2) {
            // another thread created a descriptor between the check and the open, which took fd: fd is no longer
            // closed, and the descriptor opened here is not needed
            ::close(nfd);
#ifdef DEBUG
            record.open(fd);
#endif
            continue;
        }
        // the null device is on a standard descriptor that was closed; standard descriptors are inherited by the
        // programs that the process starts (as at startup, qore_ensure_standard_fds())
#ifdef DEBUG
        record.reopened(nfd);
#endif
        if (q_refill_clear_cloexec(nfd) < 0) {
            // the descriptor is left open (close-on-exec), so that the number stays taken
            xsink->raiseErrnoException("SANDBOX-STANDARD-DESCRIPTOR-ERROR", errno, "cannot activate the sandbox: "
                "standard descriptor %d was reopened on the null device, but cannot be made inheritable by the "
                "programs that the process starts", nfd);
            return -1;
        }
        if (nfd != fd) {
            // another thread changed the descriptor table meanwhile, and the open took another standard descriptor
            // that was closed: the descriptors are checked again from the first one, as a lower one may be closed
            fd = -1;
        }
    }
    // the standard descriptors are open: from now on no descriptor that the library creates takes their numbers, also
    // when a descriptor that another thread held on one of them is closed later (qore#8533)
    qore_standard_descriptors_reserved.store(true);
    return 0;
#endif
}

int qore_qf_private::openFd(const char* fn, int flags, int mode, ExceptionSink* xsink) {
    // a descriptor opened for code that the standard-stream rule restricts never takes the number of a standard
    // descriptor that the process has closed (qore#8347)
    return moveFromStandardDescriptor(openFdIntern(fn, flags, mode, xsink));
}

int qore_qf_private::openFdIntern(const char* fn, int flags, int mode, ExceptionSink* xsink) {
    // the policy checked the name before the open; the file actually opened is checked after it
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    // the access mode 3 (O_WRONLY|O_RDWR) is not one of the three access modes: the descriptor that the system gives
    // for it has neither read nor write access, which the policy cannot classify, so a file is not opened with it
    // under a policy, as qore_pinned_path_open() does not (qore#8865)
    if (smh && (flags & QORE_OPEN_ACCESS_MODE) == QORE_OPEN_ACCESS_MODE) {
        errno = EINVAL;
        return -1;
    }
    // a file is truncated only once it is known to be the one the policy allows: O_TRUNC is never given to the open
    // under a policy, also with O_RDONLY, with which an open truncates the file on some systems (ex: Linux); the
    // system ignores O_TRUNC with O_PATH, and so does a file opened under a policy
#ifdef O_PATH
    bool trunc = smh && (flags & O_TRUNC) && !(flags & O_PATH);
#else
    bool trunc = smh && (flags & O_TRUNC);
#endif
    int oflags = trunc ? (flags & ~O_TRUNC) : flags;
#ifdef O_NOCTTY
    // under a policy, a file opened never becomes the controlling terminal of the process (qore#7498)
    if (smh) {
        oflags |= O_NOCTTY;
    }
#endif
#ifdef DEBUG
    // test hook: a concurrent change of the file system between the check of the name and the open
    if (smh) {
        qore_dbg_fs_swap_on_open(fn);
    }
#endif
    int nfd;
#ifndef _Q_WINDOWS
    if (smh) {
        // under a policy, the file opened or created is the one checked (qore#7518): the path is pinned (for a
        // creation, the directory that the file is created in; otherwise the file), and the file is opened relative
        // to it without following a link, so that nothing is opened or created elsewhere before the check of the file
        // opened below
        nfd = openPinned(*smh.get(), fn, oflags, mode, qore_open_access_mode(flags), xsink);
        if (nfd == -2) {
            return -1;
        }
    } else
#endif
    // a file opened by the library is never inherited by a program the process starts (with system(),
    // backquote(), fork() and exec(), or a module)
#ifndef _Q_WINDOWS
    nfd = qore_cancellable_openat(AT_FDCWD, fn, oflags, mode, xsink, "file open");
    if (nfd == QORE_OPEN_CANCELLED) {
        return -1;
    }
#else
    nfd = ::open(fn, oflags, mode);
#endif
    if (nfd < 0 || !smh) {
        return nfd;
    }
    ExceptionSink local_xsink;
    if (q_check_opened_file_policy(*smh.get(), nfd, fn, qore_open_access_mode(flags),
            xsink ? xsink : &local_xsink)) {
        ::close(nfd);
        if (!xsink) {
            local_xsink.clear();
        }
        errno = EACCES;
        return -1;
    }
    if (trunc && truncate_open_file(nfd, flags)) {
        int err = errno;
        ::close(nfd);
        errno = err;
        return -1;
    }
    return nfd;
}

bool q_source_read_policy_applies() {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    // only a load of library code reads as library code: the files of a library module loaded into a container are
    // read by their loaders as library code, and any other source read during the load with the policy
    return smh && !qore_module_load_is_trusted();
}

FILE* q_open_policy_checked_source(const char* fn, ExceptionSink* xsink) {
    // the name is checked first: nothing about a file that the policy denies is told
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh && !smh->checkFilesystemAccess(fn, QSEC_READ, xsink)) {
            return nullptr;
        }
    }
#ifdef _Q_WINDOWS
    int fd = q_open_policy_checked(fn, O_RDONLY, 0, xsink);
    if (fd < 0) {
        return nullptr;
    }
    FILE* fp = _fdopen(fd, "r");
    if (!fp) {
        int err = errno;
        ::close(fd);
        errno = err;
    }
    return fp;
#else
    // O_NONBLOCK: a FIFO with the name of a source does not block the parse
    int fd = q_open_policy_checked(fn, O_RDONLY | O_NONBLOCK, 0, xsink);
    if (fd < 0) {
        return nullptr;
    }
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        int err = errno;
        ::close(fd);
        errno = err;
        return nullptr;
    }
    if (!S_ISREG(sbuf.st_mode)) {
        ::close(fd);
        errno = S_ISDIR(sbuf.st_mode) ? EISDIR : EINVAL;
        return nullptr;
    }
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0) {
        fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    }
    FILE* fp = fdopen(fd, "r");
    if (!fp) {
        int err = errno;
        ::close(fd);
        errno = err;
    }
    return fp;
#endif
}

int q_read_policy_checked_source(const char* fn, std::string& out, ExceptionSink* xsink) {
    FILE* fp = q_open_policy_checked_source(fn, xsink);
    if (!fp) {
        return -1;
    }
    ON_BLOCK_EXIT(fclose, fp);
    out.clear();
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, fp)) > 0) {
        out.append(buf, n);
    }
    if (ferror(fp)) {
        errno = EIO;
        return -1;
    }
    return 0;
}

void q_dbg_fs_swap_point(const char* name) {
#ifdef DEBUG
    qore_dbg_fs_swap_on_open(name);
#endif
}

int q_open_policy_checked(const char* fn, int flags, int mode, ExceptionSink* xsink) {
    return qore_qf_private::openFd(fn, flags, mode, xsink);
}

int QoreFile::open(const char *fn, int flags, int mode, const QoreEncoding *cs) {
    if (fn) {
        // this API cannot raise an exception; a denied open fails like one denied by the operating system
        ExceptionSink xsink;
        if (qore_qf_private::checkOpenAccess(fn, flags, &xsink)) {
            xsink.clear();
            errno = EACCES;
            return -1;
        }
    }
    return priv->open(fn, flags, mode, cs);
}

int qore_file_ops::openCheckAccessImpl(QoreFile* b, ExceptionSink* xsink, const char* fn, int flags, int mode, const QoreEncoding* cs) {
    if (fn && qore_qf_private::checkOpenAccess(fn, flags, xsink)) {
        return -1;
    }
    return b->priv->open(fn, flags, mode, cs, xsink);
}

int QoreFile::open2(ExceptionSink* xsink, const char *fn, int flags, int mode, const QoreEncoding *cs) {
    if (!fn) {
        xsink->raiseException("FILE-OPEN2-ERROR", "no file name given");
        return -1;
    }

    if (priv->special_file) {
        xsink->raiseException("FILE-OPEN2-ERROR", "system files cannot be reopened");
        return -1;
    }

    // Check sandbox security restrictions
    if (qore_qf_private::checkOpenAccess(fn, flags, xsink)) {
        return -1;
    }

    int rc;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink)) {
            return -1;
        }

        rc = priv->open_intern(fn, flags, mode, cs, xsink);
    }

    if (rc) {
        if (!*xsink) {
            // the message names the file in the form for the code that it is built for (qore#7507, qore#7662)
            xsink->raiseErrnoException("FILE-OPEN2-ERROR", errno, "cannot open '%s'", qore_msg_path(fn).c_str());
        }
        return -1;
    }

    return 0;
}

int QoreFile::redirect(QoreFile& file, ExceptionSink* xsink) {
    return priv->redirect(*file.priv, xsink);
}

int QoreFile::readLine(QoreString &str) {
    return priv->readLine(str);
}

QoreStringNode* QoreFile::readLine(ExceptionSink* xsink) {
    return priv->readLine(true, xsink);
}

QoreStringNode* QoreFile::readLine(bool incl_eol, ExceptionSink* xsink) {
    return priv->readLine(incl_eol, xsink);
}

int QoreFile::readLine(QoreString &str, bool incl_eol) {
    return priv->readLine(str, incl_eol);
}

QoreStringNode* QoreFile::readUntil(const char* bytes, bool incl_bytes, ExceptionSink* xsink) {
    return priv->readUntil(bytes, incl_bytes, xsink);
}

QoreStringNode* qore_file_ops::readUntilTextImpl(QoreFile* b, const QoreString& eol, bool incl_eol, ExceptionSink* xsink) {
    return b->priv->readUntilText(eol, incl_eol, xsink);
}

int QoreFile::readUntil(char byte, QoreString& str, bool incl_byte) {
    return priv->readUntil(byte, str, incl_byte);
}

int QoreFile::readUntil(const char* bytes, QoreString& str, bool incl_bytes) {
    return priv->readUntil(bytes, str, incl_bytes);
}

size_t QoreFile::setPos(size_t pos) {
    AutoLocker al(priv->m);
    assert(!priv->in_non_block);

    if (!priv->is_open)
        return -1;

    // the text at the new position is read from the initial shift state
    return priv->seek(pos, SEEK_SET);
}

size_t QoreFile::setPos(size_t pos, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    if (!priv->is_open)
        return -1;

    // the text at the new position is read from the initial shift state
    return priv->seek(pos, SEEK_SET);
}

// FIXME: deleteme
size_t QoreFile::getPos() {
    return priv->getPos();
}

size_t QoreFile::getPos() const {
    return priv->getPos();
}

QoreStringNode* QoreFile::getchar(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
        return nullptr;
    }

    // a character of text in a stateful encoding is read in the shift state left by the text read before it
    if (priv->useDecoder(true)) {
        return priv->readDecoderChar(xsink);
    }

    // a character read after the start of the file is not the start of a text, which can start with a byte order
    // mark (qore#8686); at the start of the text, a byte order mark is consumed and gives the byte order of the
    // characters read (in a generic encoding, ex: "UTF-16", of the text after it), as with read() (qore#8779).  The
    // start is checked only in an encoding that has a byte order mark, and once per call; once a read has returned
    // data, no system call is made for it (see qore_qf_private::start_passed), and the state is checked first
    const QoreEncoding* enc;
    // the bytes of the first character read at the start of a pipe in place of a byte order mark
    char first[4];
    size_t first_len = 0;
    bool regular = false;
    if (priv->start_passed.load(std::memory_order_relaxed) || !priv->canStartWithBom()
            || !priv->atTextStart(regular)) {
        enc = priv->getTextEncoding(false);
    } else {
        enc = regular ? priv->getRegularStartEncoding(xsink) : priv->readStreamStartEncoding(first, first_len, xsink);
        if (!enc) {
            return nullptr;
        }
    }
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(enc));

    if (!first_len) {
        int c = priv->readChar(xsink);
        if (c < 0) {
            return nullptr;
        }
        str->concat((char)c);
    } else {
        str->concat(first, first_len);
    }
    if (!enc->isMultiByte()) {
        // a single-byte encoding: only US-ASCII has bytes that are not characters
        if (q_check_read_text(**str, priv->encoding_errors, "ReadOnlyFile", "getchar", "character read", xsink)) {
            return nullptr;
        }
        return str.release();
    }

    // the bytes of a multi-byte character are read one at a time, and each byte is checked as it is read, so that
    // no byte after an invalid one is read, except for the rest of its code unit (qore#6620)
    // true if the bytes read start with an invalid code unit (and are not a character cut off by the end of the file)
    bool invalid_unit = false;
    while (true) {
        qore_offset_t rc = enc->getCharLen(str->c_str(), str->size());
        if (rc > 0) {
            assert((size_t)rc == str->size());
            return str.release();
        }
        // a character function that asks for more bytes than a character of the encoding has is not followed
        if (!rc || str->size() >= (size_t)enc->getMaxCharWidth()) {
            invalid_unit = !rc;
            // an invalid byte sequence
            break;
        }
        int c = priv->readChar(xsink);
        if (c < 0) {
            // a wait for data that was cancelled has raised its exception
            if (*xsink) {
                return nullptr;
            }
            // the character is cut off by the end of the file
            break;
        }
        str->concat((char)c);
    }

    // in an encoding of code units of more than one byte (UTF-16, UTF-32), the rest of the last code unit is read,
    // so that the next read starts at a code unit boundary, in either byte order
    const size_t unit = enc->getMinCharWidth();
    while (unit > 1 && (str->size() % unit)) {
        int c = priv->readChar(xsink);
        if (c < 0) {
            if (*xsink) {
                return nullptr;
            }
            break;
        }
        str->concat((char)c);
    }

    // the invalid sequence is its first code unit: in a regular file, the bytes read after it are given back, so
    // that the next character read starts after the invalid code unit (ex: UTF-8 E2 41: the 0x41 is the next
    // character read; UTF-16LE 3D D8 41 00, an unpaired surrogate: "A" is); on a pipe or a device, they stay
    // consumed and are returned with it
    if (invalid_unit && str->size() > unit && priv->isRegularFile()) {
        size_t extra = str->size() - unit;
        if (lseek(priv->fd, -static_cast<off_t>(extra), SEEK_CUR) >= 0) {
            str->terminate(unit);
        }
    }

    // the bytes read are not a valid character
    if (priv->encoding_errors == qore_encoding_errors_t::RAISE) {
        // text in a generic Unicode encoding without a byte order mark is named as declared (qore#8779)
        const QoreEncoding* name_enc = priv->getMessageEncoding(enc);
        q_raise_invalid_read_text(xsink, "ReadOnlyFile", "getchar", "character read", name_enc ? name_enc : enc, 0);
        return nullptr;
    }
    if (priv->encoding_errors == qore_encoding_errors_t::LATIN1) {
        str->setEncoding(QCS_ISO_8859_1);
    }
    return str.release();
}

QoreStringNode* QoreFile::getchar() {
    int c;
    {
        AutoLocker al(priv->m);
        assert(!priv->in_non_block);

        if (!priv->is_open)
            return nullptr;

        c = priv->readChar(nullptr);
    }

    if (c < 0)
        return nullptr;

    QoreStringNode* str = new QoreStringNode(priv->charset);
    str->concat((char)c);
    return str;
}

int64 QoreFile::write(const void* data, size_t len, ExceptionSink* xsink) {
    if (priv->inheritedOutput(len, xsink)) {
        return *xsink ? -1 : 0;
    }
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink) || priv->checkWriteOpen(xsink)) {
        return -1;
    }

    if (!len) {
        return 0;
    }

    return priv->write(data, len, xsink);
}

int64 QoreFile::write(const QoreString *str, ExceptionSink* xsink) {
    if (priv->inheritedOutput(str ? str->strlen() : 0, xsink)) {
        return *xsink ? -1 : 0;
    }
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink) || priv->checkWriteOpen(xsink)) {
        return -1;
    }

    if (!str) {
        return 0;
    }

    TempEncodingHelper wstr(str, priv->charset, xsink);
    if (*xsink)
        return -1;

    //printd(0, "QoreFile::write() str priv->charset=%s, priv->charset=%s\n", str->getEncoding()->code, priv->charset->code);

    return priv->write(wstr->c_str(), wstr->strlen(), xsink);
}

int64 QoreFile::write(const BinaryNode* b, ExceptionSink* xsink) {
    if (priv->inheritedOutput(b ? b->size() : 0, xsink)) {
        return *xsink ? -1 : 0;
    }
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink) || priv->checkWriteOpen(xsink)) {
        return -1;
    }

    if (!b) {
        return 0;
    }

    return priv->write(b->getPtr(), b->size(), xsink);
}

int QoreFile::read(QoreString &str, qore_offset_t size, ExceptionSink* xsink) {
    str.clear();

    if (!size) {
        return 0;
    }
    // the number of bytes requested; readBlock() sets size to the number of bytes read
    const qore_offset_t req_size = size;

    char *buf;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
            return -1;
        }

        buf = priv->readBlock(size, -1, "read", xsink);
    }
    if (!buf) {
        return -1;
    }

    str.takeAndTerminate(buf, size, priv->charset);
    // a character cut off by the number of bytes read is not an error
    if (q_check_read_text(str, priv->encoding_errors, "ReadOnlyFile", "read", "text read", xsink, 0,
            req_size > 0 && size == req_size)) {
        return -1;
    }
    return 0;
}

QoreStringNode* QoreFile::read(qore_offset_t size, ExceptionSink* xsink) {
    return priv->readString(size, -1, "read", xsink);
}

QoreStringNode* QoreFile::read(qore_offset_t size, int timeout_ms, ExceptionSink* xsink) {
    return priv->readString(size, timeout_ms, "read", xsink);
}

int QoreFile::readBinary(BinaryNode& b, qore_offset_t size, ExceptionSink* xsink) {
    b.clear();

    if (!size)
        return 0;

    char *buf;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
            return -1;
        }

        buf = priv->readBlock(size, -1, "readBinary", xsink);
    }
    if (!buf)
        return -1;

    std::unique_ptr<char, decltype(&free)> buf_guard(buf, &free);
    if (size)
        b.append(buf_guard.get(), size);
    return 0;
}

BinaryNode* QoreFile::readBinary(qore_offset_t size, ExceptionSink* xsink) {
    if (!size)
        return nullptr;

    char *buf;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
            return nullptr;
        }

        buf = priv->readBlock(size, -1, "readBinary", xsink);
    }
    if (!buf)
        return nullptr;

    return new BinaryNode(buf, size);
}

BinaryNode* QoreFile::readBinary(qore_offset_t size, int timeout_ms, ExceptionSink* xsink) {
    if (!size)
        return nullptr;

    char *buf;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
            return nullptr;
        }

        buf = priv->readBlock(size, timeout_ms, "readBinary", xsink);
    }
    if (!buf)
        return nullptr;

    return new BinaryNode(buf, size);
}

BinaryNode* QoreFile::readShortBinary(qore_offset_t size, int timeout_ms, ExceptionSink* xsink) {
    if (!size) {
        return nullptr;
    }

    qore_offset_t limit = size < 0 ? DEFAULT_FILE_BUFSIZE : size;
    if (limit < 0) {
        limit = DEFAULT_FILE_BUFSIZE;
    }

    // the buffer has the size asked for, whatever there is to read
    if (qore_sb_check_large_alloc(static_cast<size_t>(limit), xsink, "readShortBinary()")) {
        return nullptr;
    }
    // nothing is read if there is no memory for it
    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    if (rv->preallocate(limit, xsink)) {
        return nullptr;
    }

    qore_offset_t rc = -1;
    {
        AutoLocker al(priv->m);
        if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
            return nullptr;
        }

        rc = priv->readData(const_cast<void*>(rv->getPtr()), limit, timeout_ms, "readShortBinary", xsink);
    }

    if (rc <= 0) {
        return nullptr;
    }

    rv->setSize(rc);
    return rv.release();
}

size_t QoreFile::read(void* ptr, size_t limit, int timeout_ms, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkNonBlock(xsink) || priv->checkReadOpen(xsink)) {
        return 0;
    }
    if (!limit) {
        return 0;
    }
    qore_offset_t rc = priv->readData(ptr, limit, timeout_ms, "read", xsink, "FILE-READ-TIMEOUT-ERROR", false);
    if (rc < 0) {
        return 0;
    }
    if (rc > 0) {
        priv->do_read_event_unlocked(rc, rc, limit);
    }
    return (size_t)rc;
}

int QoreFile::writei1(char i, ExceptionSink* xsink) {
    return priv->writeCheck((char *)&i, 1, xsink);
}

int QoreFile::writei2(short i, ExceptionSink* xsink) {
    i = htons(i);
    return priv->writeCheck((char *)&i, 2, xsink);
}

int QoreFile::writei4(int i, ExceptionSink* xsink) {
    i = htonl(i);
    return priv->writeCheck((char *)&i, 4, xsink);
}

int QoreFile::writei8(int64 i, ExceptionSink* xsink) {
    i = i8MSB(i);
    return priv->writeCheck((char *)&i, 8, xsink);
}

int QoreFile::writei2LSB(short i, ExceptionSink* xsink) {
    i = i2LSB(i);
    return priv->writeCheck((char *)&i, 2, xsink);
}

int QoreFile::writei4LSB(int i, ExceptionSink* xsink) {
    i = i4LSB(i);
    return priv->writeCheck((char *)&i, 4, xsink);
}

int QoreFile::writei8LSB(int64 i, ExceptionSink* xsink) {
    i = i8LSB(i);
    return priv->writeCheck((char *)&i, 8, xsink);
}

int QoreFile::readu1(unsigned char *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 1);
    if (rc != 1)
        return -1;
    return 0;
}

int QoreFile::readu2(unsigned short *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 2);
    if (rc != 2)
        return -1;

    *val = ntohs(*val);
    return 0;
}

int QoreFile::readu4(unsigned int *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 4);
    if (rc != 4)
        return -1;

    *val = ntohl(*val);
    return 0;
}

int QoreFile::readu2LSB(unsigned short *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 2);
    if (rc != 2)
        return -1;

    *val = LSBi2(*val);
    return 0;
}

int QoreFile::readu4LSB(unsigned int *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 4);
    if (rc != 4)
        return -1;

    *val = LSBi4(*val);
    return 0;
}

int QoreFile::readi1(char *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 1);
    if (rc != 1)
        return -1;
    return 0;
}

int QoreFile::readi2(short *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 2);
    if (rc != 2)
        return -1;

    *val = ntohs(*val);
    return 0;
}

int QoreFile::readi4(int *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 4);
    if (rc != 4)
        return -1;

    *val = ntohl(*val);
    return 0;
}

int QoreFile::readi8(int64 *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 8);
    if (rc != 8)
        return -1;

    *val = MSBi8(*val);
    return 0;
}

int QoreFile::readi2LSB(short *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 2);
    if (rc != 2)
        return -1;

    *val = LSBi2(*val);
    return 0;
}

int QoreFile::readi4LSB(int *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 4);
    if (rc != 4)
        return -1;

    *val = LSBi4(*val);
    return 0;
}

int QoreFile::readi8LSB(int64 *val, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    int rc = priv->readCheck(xsink, val, 8);
    if (rc != 8)
        return -1;

    *val = LSBi8(*val);
    return 0;
}

bool QoreFile::isOpen() const {
    return priv->isOpen();
}

bool QoreFile::isDataAvailable(int timeout_ms, ExceptionSink* xsink) const {
    return priv->isDataAvailable(timeout_ms, xsink);
}

int QoreFile::getPollableDescriptor() const {
    return priv->fd;
}

int QoreFile::getFD() const {
    return priv->fd;
}

#ifdef HAVE_TERMIOS_H
int qore_file_ops::setTerminalAttributesImpl(QoreFile* b, int action, QoreTermIOS *ios, ExceptionSink* xsink) {
    return b->priv->setTerminalAttributes(action, ios, xsink);
}

int qore_file_ops::getTerminalAttributesImpl(QoreFile* b, QoreTermIOS *ios, ExceptionSink* xsink) {
    return b->priv->getTerminalAttributes(ios, xsink);
}
#endif

void qore_file_ops::setEventQueueImpl(QoreFile* b, ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    b->priv->setEventQueue(xsink, q, arg, with_data);
}

int qore_file_ops::setEventQueueMarkedImpl(QoreFile* b, ExceptionSink* xsink, Queue* q, QoreValue arg,
        bool with_data, const QoreObject* parent, bool was_registered) {
    return b->priv->setEventQueue(xsink, q, arg, with_data, parent, was_registered);
}

void qore_file_ops::cleanupImpl(QoreFile* b, ExceptionSink* xsink) {
    b->priv->cleanup(xsink);
}

QoreListNode* QoreFile::stat(ExceptionSink* xsink) const {
    return priv->stat(xsink);
}

QoreHashNode* QoreFile::hstat(ExceptionSink* xsink) const {
    return priv->hstat(xsink);
}

#ifdef __linux__
static bool q_posix_acl_access_nontrivial(const unsigned char* buf, ssize_t len) {
    // POSIX ACL xattr layout (<linux/posix_acl_xattr.h>):
    // 4-byte little-endian a_version (2) + 8-byte entries (le16 e_tag, le16 e_perm, le32 e_id)
    constexpr ssize_t kHeaderSize = 4;
    constexpr ssize_t kEntrySize = 8;
    if (len < kHeaderSize + kEntrySize) {
        return false;
    }
    uint32_t ver = static_cast<uint32_t>(buf[0])
        | (static_cast<uint32_t>(buf[1]) << 8)
        | (static_cast<uint32_t>(buf[2]) << 16)
        | (static_cast<uint32_t>(buf[3]) << 24);
    if (ver != 2 || ((len - kHeaderSize) % kEntrySize) != 0) {
        // non-empty ACL xattr with unknown version or unexpected layout: treat conservatively as non-trivial
        return true;
    }
    size_t count = static_cast<size_t>((len - kHeaderSize) / kEntrySize);
    for (size_t i = 0; i < count; ++i) {
        size_t off = kHeaderSize + i * kEntrySize;
        uint16_t tag = static_cast<uint16_t>(buf[off]) | (static_cast<uint16_t>(buf[off + 1]) << 8);
        // base POSIX mode tags: ACL_USER_OBJ (0x01), ACL_GROUP_OBJ (0x04), ACL_OTHER (0x20)
        if (tag != 0x01 && tag != 0x04 && tag != 0x20) {
            return true;
        }
    }
    return false;
}

static bool q_linux_xattr_missing(int err) {
#ifdef ENOATTR
    return err == ENODATA || err == ENOATTR;
#else
    return err == ENODATA;
#endif
}

static bool q_linux_xattr_unsupported(int err) {
    return err == ENOTSUP || err == EOPNOTSUPP;
}

template <typename GetXattrFn>
static int q_linux_xattr_has_acl_fn(GetXattrFn&& get_fn, bool is_dir, bool& has_acl) {
    has_acl = false;
    // stack buffer holds up to 63 entries; ERANGE means > 63 entries (> 3 base tags), so non-trivial
    unsigned char buf[512];
    ssize_t rc;
    do {
        rc = get_fn("system.posix_acl_access", buf, sizeof(buf));
    } while (rc < 0 && errno == EINTR);
    if (rc > 0) {
        if (q_posix_acl_access_nontrivial(buf, rc)) {
            has_acl = true;
            return 0;
        }
    } else if (rc < 0) {
        if (errno == ERANGE) {
            has_acl = true;
            return 0;
        }
        if (q_linux_xattr_unsupported(errno)) {
            return 0;
        }
        if (!q_linux_xattr_missing(errno)) {
            return -1;
        }
    }

    if (is_dir) {
        ssize_t drc;
        do {
            drc = get_fn("system.posix_acl_default", nullptr, 0);
        } while (drc < 0 && errno == EINTR);
        // 4-byte header + at least one 8-byte entry
        if (drc >= 12) {
            has_acl = true;
            return 0;
        }
        if (drc < 0) {
            if (errno == ERANGE) {
                has_acl = true;
                return 0;
            }
            if (q_linux_xattr_missing(errno) || q_linux_xattr_unsupported(errno)) {
                return 0;
            }
            return -1;
        }
    }

    return 0;
}

int q_linux_path_xattr_has_acl(const char* path, bool is_dir, bool follow, bool& has_acl) {
    if (follow) {
        return q_linux_xattr_has_acl_fn(
            [path](const char* name, void* buf, size_t size) -> ssize_t {
                return getxattr(path, name, buf, size);
            },
            is_dir, has_acl);
    }
    return q_linux_xattr_has_acl_fn(
        [path](const char* name, void* buf, size_t size) -> ssize_t {
            return lgetxattr(path, name, buf, size);
        },
        is_dir, has_acl);
}
#elif defined(__APPLE__)
static int q_apple_check_acl_result(acl_t acl, bool& has_acl) {
    has_acl = false;
    if (acl) {
        acl_entry_t entry = nullptr;
        // On Darwin/macOS, acl_get_entry() returns 0 when an entry is retrieved and -1 when none remain
        has_acl = (acl_get_entry(acl, ACL_FIRST_ENTRY, &entry) == 0);
        acl_free(acl);
        return 0;
    }
    // On macOS, acl_get_* returns NULL with ENOENT when no extended ACL exists
    // (target existence was already verified by stat/lstat/fstat)
    if (errno == ENOENT || errno == ENOTSUP || errno == EOPNOTSUPP || errno == EINVAL) {
        return 0;
    }
    return -1;
}
#endif

int q_fd_has_acl(int fd, bool& has_acl) {
    has_acl = false;
    struct stat sbuf;
    if (fstat(fd, &sbuf)) {
        return -1;
    }
#ifdef __linux__
    return q_linux_xattr_has_acl_fn(
        [fd](const char* name, void* buf, size_t size) -> ssize_t {
            return fgetxattr(fd, name, buf, size);
        },
        S_ISDIR(sbuf.st_mode), has_acl);
#elif defined(__APPLE__)
    return q_apple_check_acl_result(acl_get_fd_np(fd, ACL_TYPE_EXTENDED), has_acl);
#else
    return 0;
#endif
}

int q_path_has_acl(const char* path, bool follow, bool& has_acl) {
    has_acl = false;
    struct stat sbuf;
#ifdef HAVE_LSTAT
    if ((follow ? stat(path, &sbuf) : lstat(path, &sbuf))) {
#else
    if (stat(path, &sbuf)) {
#endif
        return -1;
    }
#ifdef __linux__
    if (!follow && S_ISLNK(sbuf.st_mode)) {
        // symbolic links cannot hold POSIX ACLs on Linux
        return 0;
    }
    return q_linux_path_xattr_has_acl(path, S_ISDIR(sbuf.st_mode), follow, has_acl);
#elif defined(__APPLE__)
    acl_t acl = follow ? acl_get_file(path, ACL_TYPE_EXTENDED) : acl_get_link_np(path, ACL_TYPE_EXTENDED);
    return q_apple_check_acl_result(acl, has_acl);
#else
    return 0;
#endif
}

bool QoreFile::hasAcl(ExceptionSink* xsink) const {
    return priv->hasAcl(xsink);
}

#ifdef Q_HAVE_STATVFS
QoreHashNode* QoreFile::statvfs(ExceptionSink* xsink) const {
   return priv->statvfs(xsink);
}
#endif

bool qore_file_refers_to_standard_stream(const QoreFile& f) {
    const qore_qf_private* priv = qore_qf_private::get(f);
    AutoLocker al(priv->m);
    return priv->refersToStandardStream();
}

bool qore_file_has_standard_descriptor(const QoreFile& f) {
    const qore_qf_private* priv = qore_qf_private::get(f);
    AutoLocker al(priv->m);
    return priv->hasStandardDescriptor();
}

bool QoreFile::isTty() const {
    return priv->isTty();
}

int QoreFile::detachFd() {
    return priv->detachFd();
}

QoreObject* File::startPollRead(ExceptionSink* xsink, QoreObject* self, const char* path, int64 to_read, bool to_string) {
    ref();
    ReferenceHolder<FileReadPollOperation> poller(
        new FileReadPollOperation(xsink, this, path, to_read, to_string), xsink
    );
    if (*xsink) {
        return nullptr;
    }

    SocketPollOperationBase* p = *poller;
    // the operation is created for the code that calls the method (qore#9565)
    ReferenceHolder<QoreObject> rv(qore_new_caller_object(self, QC_FILEPOLLOPERATION, getProgram(),
        *poller), xsink);
    // the object's now
    poller.release();
    if (!*xsink) {
        p->setSelf(*rv);
        qore_poll_op_set_member(rv, "sock", self->objectRefSelf(), xsink);
        qore_poll_op_set_member(rv, "goal", new QoreStringNode("read-done"), xsink);
    }
    return rv.release();
}

File::File(const QoreEncoding *cs) : QoreFile(cs) {
}

File::~File() {
}

void File::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        qore_file_ops(this).cleanup(xsink);
        delete this;
    }
}

void File::deref() {
    if (ROdereference()) {
        ExceptionSink xsink;
        qore_file_ops(this).cleanup(&xsink);
        delete this;
    }
}

QoreListNode* qore_qf_private::getValuesForCheck() {
    // the event argument and the event queue are read with the small lock that protects them, not with the file's lock,
    // which a read can hold while it blocks (qore#7882); the values that the event queue holds, which only the file
    // reaches, are given too (the queue's lock is taken after the small lock, and is held only briefly: a queue
    // releases values with it released)
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        ReferenceHolder<QoreListNode> qv(&xs);
        {
            AutoLocker el(event_m);
            if (event_arg) {
                rv->push(event_arg.refSelf(), nullptr);
            }
            if (event_queue) {
                qv = qore_queue_check_values(event_queue);
                if (!qv) {
                    return nullptr;
                }
            }
        }
        if (qv) {
            ConstListIterator i(*qv);
            while (i.next()) {
                rv->push(i.getReferencedValue(), nullptr);
            }
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

#ifdef DEBUG
void qore_dbg_file_with_io_lock(File* f, const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
    // the lock that a read holds while it blocks, held while the code runs (tests, qore#7882)
    qore_qf_private* priv = qore_qf_private::get(*f);
    AutoLocker al(priv->m);
    code->execValue(nullptr, xsink).discard(xsink);
}
#endif

QoreListNode* qore_file_check_values(AbstractPrivateData* pd) {
    return qore_qf_private::get(*static_cast<File*>(pd))->getValuesForCheck();
}

QoreListNode* qore_pollable_base_check_values(AbstractPrivateData* pd) {
    // the private data of an object of this class is a subclass: dispatch known pollable types (File and
    // QoreSocketObject, which covers Socket and HTTPClient); any other subclass fails closed
    AbstractPollableIoObjectBase* base = static_cast<AbstractPollableIoObjectBase*>(pd);
    if (File* f = dynamic_cast<File*>(base)) {
        return qore_qf_private::get(*f)->getValuesForCheck();
    }
    if (QoreSocketObject* s = dynamic_cast<QoreSocketObject*>(base)) {
        return qore_socket_check_values(s);
    }
    return nullptr;
}
