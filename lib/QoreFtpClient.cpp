/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFtpClient.cpp

    thread-safe QoreFtpClient object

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
#include <qore/QoreFtpClient.h>
#include <qore/QoreURL.h>
#include <qore/QoreSocket.h>

#include "qore/intern/QC_FtpClient.h"
#include "qore/intern/QC_FtpControlPollOperation.h"
#include "qore/intern/QC_FtpDataPollOperation.h"
#include "qore/intern/QC_Queue.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QC_SSLTrustStore.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QoreUriReference.h"
#include "qore/intern/FileInputStream.h"
#include "qore/intern/FileOutputStream.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/qore_socket_private.h"

#include <string_view>
#include <atomic>
#include <memory>
#include <mutex>
#include <new>
#include <utility>
#include <vector>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/qore_url_authority.h"

#define FTPDEBUG 5

static std::atomic<unsigned long long> ftp_get_tmp_seq{0};

//! to set the FTP mode
enum qore_ftp_mode {
    FTP_MODE_UNKNOWN,
    FTP_MODE_PORT,
    FTP_MODE_PASV,
    FTP_MODE_EPSV
    //FTP_MODE_LPSV
};

static void qore_ftp_raise_poll_result_exception(const QoreHashNode* ex, ExceptionSink* xsink) {
    QoreValue err = ex->getKeyValue("err");
    QoreValue desc = ex->getKeyValue("desc");
    QoreValue arg = ex->getKeyValue("arg");
    // an operation that ended with an error while the thread is cancelled reports the cancellation, whatever ended
    // it: a close of its socket by the code that the cancellation ends, or the peer's reaction to that (see
    // qore_socket_raise_pending_cancel(), issue #5793)
    if (qore_socket_raise_pending_cancel("FTP socket operation", xsink)) {
        return;
    }
    // note: these values can be held in inline short string storage, which has no QoreStringNode;
    // the node value helper materializes such values so that a reference can be taken
    QoreStringNodeValueHelper err_str(err);
    QoreStringNodeValueHelper desc_str(desc);
    xsink->raiseException(
        err.getType() == NT_STRING
            ? err_str.getReferencedValue()
            : new QoreStringNode("FTP-ASYNC-IO-ERROR"),
        desc.getType() == NT_STRING
            ? desc_str.getReferencedValue()
            : new QoreStringNode("async FTP socket operation failed"),
        arg.refSelf());
}

static void qore_ftp_record_timeout_warning(QoreSocketObject* sock, const char* timeout_op, int64 start_us) {
    if (!sock || !timeout_op || start_us <= 0) {
        return;
    }
    my_socket_priv* priv = my_socket_priv::getPriv(*sock);
    AutoLocker al(priv->m);
    if (priv->socket) {
        int64 dt = q_get_monotonic_us() - start_us;
        qore_socket_private::get(*priv->socket)->recordOperationWarning(timeout_op, dt > 0 ? dt : 0);
    }
}

static int qore_ftp_check_controller_result(const QoreHashNode* result, const char* what, ExceptionSink* xsink,
        QoreSocketObject* timeout_sock = nullptr, const char* timeout_op = nullptr, int64 start_us = 0) {
    if (!result) {
        xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s did not receive an async I/O result", what);
        return -1;
    }

    QoreValue ex = result->getKeyValue("ex");
    if (ex.getType() == NT_HASH) {
        const QoreHashNode* exh = ex.get<const QoreHashNode>();
        if (timeout_sock && timeout_op && QoreStringDataHelper(exh->getKeyValue("err")) == "SOCKET-TIMEOUT") {
            qore_ftp_record_timeout_warning(timeout_sock, timeout_op, start_us);
        }
        qore_ftp_raise_poll_result_exception(exh, xsink);
        return -1;
    }

    QoreValue canceled = result->getKeyValue("canceled");
    if (canceled.getAsBool()) {
        // a cancellation of the thread that ended the operation first is reported as such
        if (qore_socket_raise_pending_cancel(what, xsink)) {
            return -1;
        }
        xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s was canceled", what);
        return -1;
    }
    return 0;
}

static int qore_ftp_wait_controller_queue(QoreObject* queue_obj, const char* what, ExceptionSink* xsink,
        QoreSocketObject* timeout_sock = nullptr, const char* timeout_op = nullptr, int64 submit_start_us = 0) {
    const char* label = what ? what : "async I/O completion";
    SocketSyncPoll::assertNotOnIoThread("FtpClient", label, xsink);
    if (*xsink) {
        return -1;
    }

    if (!queue_obj) {
        xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s did not receive an async I/O result queue", label);
        return -1;
    }

    ReferenceHolder<Queue> queue(
        static_cast<Queue*>(queue_obj->getReferencedPrivateData(CID_QUEUE, xsink)), xsink);
    if (*xsink) {
        return -1;
    }
    if (!queue) {
        xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s received an invalid async I/O result queue", label);
        return -1;
    }

    int64 start_us = submit_start_us > 0 ? submit_start_us : ((timeout_sock && timeout_op) ? q_get_monotonic_us() : 0);
    bool timed_out = false;
    ValueHolder result(queue->shift(xsink, 0, &timed_out), xsink);
    if (*xsink) {
        return -1;
    }
    if (timed_out) {
        qore_ftp_record_timeout_warning(timeout_sock, timeout_op, start_us);
        xsink->raiseException("SOCKET-TIMEOUT", "%s timed out waiting for async I/O completion", label);
        return -1;
    }
    if (result->getType() != NT_HASH) {
        xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s expected SocketPollResultInfo from async I/O, got '%s'",
            label, result->getFullTypeName());
        return -1;
    }
    return qore_ftp_check_controller_result(result->get<const QoreHashNode>(), label, xsink,
        timeout_sock, timeout_op, start_us);
}

//! An output stream written by the async I/O thread that relays the data to the thread waiting for the transfer
/** This allows a transfer to be received into any output stream, including one that can only be written in the thread
    that created it, such as an output stream implemented in Qore: the I/O thread writes this stream, which pushes the
    data onto the completion queue of the transfer, and the waiting thread writes the data to the target stream in
    qore_ftp_wait_controller_queue_relay().

    The completion queue is created when the transfer is submitted, and data can be received as soon as it is
    submitted, so data written before the queue is set is kept and pushed onto the queue when it is set; as the
    completion result of the transfer can then already be in the queue, the waiting thread also writes any data
    queued after the completion result.
*/
class FtpRelayOutputStream : public OutputStream {
public:
    DLLLOCAL FtpRelayOutputStream() {
    }

    DLLLOCAL ~FtpRelayOutputStream() {
        ExceptionSink xsink;
        for (BinaryNode* b : pending) {
            b->deref();
        }
        if (queue) {
            queue->deref(&xsink);
        }
    }

    DLLLOCAL const char* getName() override {
        return "FtpRelayOutputStream";
    }

    //! Written by the async I/O thread; write() never blocks
    DLLLOCAL bool isIoThreadSafe() const override {
        return true;
    }

    DLLLOCAL bool isClosed() override {
        return closed;
    }

    DLLLOCAL void close(ExceptionSink* xsink) override {
        closed = true;
    }

    DLLLOCAL void write(const void* ptr, int64 count, ExceptionSink* xsink) override {
        assert(count >= 0);
        if (!count) {
            return;
        }
        SimpleRefHolder<BinaryNode> b(new BinaryNode);
        b->append(ptr, count);
        std::lock_guard<std::mutex> lck(m);
        if (queue) {
            queue->pushAndTakeRef(b.release());
        } else {
            pending.push_back(b.release());
        }
    }

    //! Sets the completion queue of the transfer and pushes any data received before
    /** @param queue_obj the completion queue object of the transfer
    */
    DLLLOCAL int setQueue(QoreObject* queue_obj, ExceptionSink* xsink) {
        Queue* q = static_cast<Queue*>(queue_obj->getReferencedPrivateData(CID_QUEUE, xsink));
        if (*xsink) {
            return -1;
        }
        std::lock_guard<std::mutex> lck(m);
        assert(!queue);
        queue = q;
        // the data counts for the creator of the queue, also if it arrived before (qore#10483)
        QoreSandboxReceivedData received;
        for (BinaryNode* b : pending) {
            queue->pushAndTakeRef(b);
        }
        pending.clear();
        return 0;
    }

private:
    //! protects the members below
    std::mutex m;
    //! the completion queue of the transfer
    Queue* queue = nullptr;
    //! data received before the queue was set
    std::vector<BinaryNode*> pending;
    bool closed = false;
};

//! The call of the write() method of the caller's stream in a transfer, which can use the client again
/** The client's lock is held during the call, as the transfer uses the connection
*/
struct FtpStreamCallState {
    //! the thread of the call, or -1
    std::atomic<int> tid{-1};
    //! set if the client object was deleted in the call: the transfer ends with an exception
    bool deleted = false;

    //! Returns true if the current thread makes the call
    DLLLOCAL bool inCall() const {
        return tid.load(std::memory_order_relaxed) == q_gettid();
    }
};

//! Marks the call for its length
class FtpStreamCallHelper {
public:
    DLLLOCAL explicit FtpStreamCallHelper(FtpStreamCallState& state) : state(state) {
        state.tid.store(q_gettid(), std::memory_order_relaxed);
    }

    DLLLOCAL ~FtpStreamCallHelper() {
        state.tid.store(-1, std::memory_order_relaxed);
    }

    FtpStreamCallHelper(const FtpStreamCallHelper&) = delete;
    FtpStreamCallHelper& operator=(const FtpStreamCallHelper&) = delete;

private:
    FtpStreamCallState& state;
};

//! Waits for the completion of a transfer that is relayed with FtpRelayOutputStream
/** Writes the data relayed to the target stream in the calling thread until the completion result of the transfer is
    received; see FtpRelayOutputStream
*/
static int qore_ftp_wait_controller_queue_relay(QoreObject* queue_obj, OutputStream* target,
        FtpStreamCallState& stream_call, const char* what, ExceptionSink* xsink,
        QoreSocketObject* timeout_sock = nullptr, const char* timeout_op = nullptr, int64 submit_start_us = 0) {
    const char* label = what ? what : "async I/O completion";
    SocketSyncPoll::assertNotOnIoThread("FtpClient", label, xsink);
    if (*xsink) {
        return -1;
    }
    ReferenceHolder<Queue> queue(static_cast<Queue*>(queue_obj->getReferencedPrivateData(CID_QUEUE, xsink)), xsink);
    if (*xsink) {
        return -1;
    }
    int64 start_us = submit_start_us > 0 ? submit_start_us : ((timeout_sock && timeout_op) ? q_get_monotonic_us() : 0);
    // the completion result, once received
    ReferenceHolder<QoreHashNode> result(xsink);
    while (true) {
        // after the completion result, only data relayed before the queue was set can follow it
        if (result && !queue->size()) {
            break;
        }
        bool timed_out = false;
        ValueHolder v(queue->shift(xsink, 0, &timed_out), xsink);
        if (*xsink) {
            return -1;
        }
        if (timed_out) {
            qore_ftp_record_timeout_warning(timeout_sock, timeout_op, start_us);
            xsink->raiseException("SOCKET-TIMEOUT", "%s timed out waiting for async I/O completion", label);
            return -1;
        }
        if (v->getType() == NT_BINARY) {
            // the data is written in the thread that called FtpClient::get() with the stream, as the caller would
            // write it itself; the stream's thread binding is not checked, as a stream meant to be written from
            // another thread, such as a PipeOutputStream, is bound to the thread that created it
            if (target->isClosed()) {
                xsink->raiseException("OUTPUT-STREAM-CLOSED-ERROR", "the %s object has already been closed",
                    target->getName());
                return -1;
            }
            const BinaryNode* b = v->get<const BinaryNode>();
            {
                FtpStreamCallHelper call(stream_call);
                target->write(b->getPtr(), b->size(), xsink);
            }
            if (*xsink) {
                return -1;
            }
            if (stream_call.deleted) {
                xsink->raiseException("OBJECT-ALREADY-DELETED", "the FtpClient object was deleted by the stream that "
                    "its transfer writes to");
                return -1;
            }
            continue;
        }
        if (v->getType() != NT_HASH || result) {
            xsink->raiseException("FTP-ASYNC-IO-ERROR", "%s expected SocketPollResultInfo from async I/O, got '%s'",
                label, v->getFullTypeName());
            return -1;
        }
        result = v.releaseAs<QoreHashNode>();
        // a transfer that failed is not waited for further
        if (qore_ftp_check_controller_result(*result, label, xsink, timeout_sock, timeout_op, start_us)) {
            return -1;
        }
    }
    return 0;
}

static void qore_ftp_cancel_and_close_controller_socket(QoreSocketObject* sock) {
    if (!sock) {
        return;
    }

    ExceptionSink xsink;
    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(&xsink), &xsink);
    if (!xsink && *ctl_obj) {
        ReferenceHolder<AsyncIoControllerPriv> ctl_priv(
            static_cast<AsyncIoControllerPriv*>(
                (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, &xsink)),
            &xsink);
        if (!xsink && *ctl_priv) {
            ctl_priv->cancelAndClose(sock, &xsink);
        }
    }
    if (xsink) {
        xsink.clear();
    }
}

static void qore_ftp_raise_file_open_error(ExceptionSink& open_xsink, const char* path, ExceptionSink* xsink) {
    // note: the description can be held in inline short string storage, which has no QoreStringNode
    QoreStringDataHelper desc(open_xsink.getExceptionDesc());
    QoreString msg(desc ? desc.c_str() : path ? path : "file open error");
    open_xsink.clear();
    xsink->raiseException("FTP-FILE-OPEN-ERROR", "%s", msg.c_str());
}

//! copies the temporary file that a download was written to to the local file
/** The temporary file is in a directory that the caller can change: it is opened again without following a link, and
    it must be the file that the download was written to (its device and inode), so that a file put in its place
    meanwhile is never copied (qore#7498)

    @param tmp_dev the device of the temporary file written
    @param tmp_ino the inode of the temporary file written
*/
static int qore_ftp_write_temp_file_to_local_path(const char* tmp_path, dev_t tmp_dev, ino_t tmp_ino,
        const char* local_path, ExceptionSink* xsink) {
#ifdef O_NOFOLLOW
    int ifd = q_open_policy_checked(tmp_path, O_RDONLY | O_NOFOLLOW, 0, xsink);
#else
    int ifd = q_open_policy_checked(tmp_path, O_RDONLY, 0, xsink);
#endif
    if (ifd < 0) {
        if (!*xsink) {
            xsink->raiseErrnoException("FTP-FILE-WRITE-ERROR", errno, "cannot open temporary file '%s'",
                qore_msg_path(tmp_path).c_str());
        }
        return -1;
    }
    {
        struct stat sbuf;
        if (fstat(ifd, &sbuf) || sbuf.st_dev != tmp_dev || sbuf.st_ino != tmp_ino) {
            ::close(ifd);
            xsink->raiseException("FTP-FILE-WRITE-ERROR", "the temporary file '%s' was replaced during the "
                "download", qore_msg_path(tmp_path).c_str());
            return -1;
        }
    }

    // the policy checked the name; the file actually opened is checked too, and it is truncated only then (qore#7498)
    int ofd = q_open_policy_checked(local_path, O_WRONLY | O_CREAT | O_TRUNC, 0644, xsink);
    if (ofd < 0) {
        int en = errno;
        ::close(ifd);
        if (!*xsink) {
            xsink->raiseErrnoException("FTP-FILE-OPEN-ERROR", en, "%s", qore_msg_path(local_path).c_str());
        }
        return -1;
    }

    // the copy buffer is on the heap rather than the stack of the calling thread, which can be a small one
    constexpr size_t buf_size = 65536;
    std::unique_ptr<char[]> buf_holder(new (std::nothrow) char[buf_size]);
    if (!buf_holder) {
        ::close(ifd);
        ::close(ofd);
        xsink->raiseException("FTP-FILE-WRITE-ERROR", "cannot allocate a copy buffer of %zu bytes", buf_size);
        return -1;
    }
    char* buf = buf_holder.get();
    unsigned cancel_check = 0;
    while (true) {
        ssize_t nr = ::read(ifd, buf, buf_size);
        if (nr < 0) {
            if (errno == EINTR) {
                continue;
            }
            int en = errno;
            ::close(ifd);
            ::close(ofd);
            xsink->raiseErrnoException("FTP-FILE-WRITE-ERROR", en, "error reading temporary file");
            return -1;
        }
        if (!nr) {
            break;
        }

        const char* ptr = buf;
        ssize_t remaining = nr;
        while (remaining) {
            if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "FTP file write")) {
                ::close(ifd);
                ::close(ofd);
                return -1;
            }
            ssize_t nw = ::write(ofd, ptr, remaining);
            if (nw < 0) {
                if (errno == EINTR) {
                    continue;
                }
                int en = errno;
                ::close(ifd);
                ::close(ofd);
                xsink->raiseErrnoException("FTP-FILE-WRITE-ERROR", en, "error writing file");
                return -1;
            }
            if (!nw) {
                ::close(ifd);
                ::close(ofd);
                xsink->raiseException("FTP-FILE-WRITE-ERROR", "short write while writing file");
                return -1;
            }
            ptr += nw;
            remaining -= nw;
        }
    }

    ::close(ifd);
    if (::close(ofd)) {
        xsink->raiseErrnoException("FTP-FILE-WRITE-ERROR", errno, "error closing file");
        return -1;
    }
    return 0;
}

class FtpStreamThreadAssignmentGuard {
public:
    DLLLOCAL FtpStreamThreadAssignmentGuard(StreamBase* stream, ExceptionSink* xsink) : stream(stream), xsink(xsink) {
    }

    DLLLOCAL int unassign() {
        assert(stream);
        stream->unassignThread(xsink);
        active = !*xsink;
        return *xsink ? -1 : 0;
    }

    DLLLOCAL int reassign() {
        if (!active) {
            return 0;
        }
        active = false;
        stream->reassignThread(xsink);
        qore_sb_adopt_stream(stream);
        return *xsink ? -1 : 0;
    }

    DLLLOCAL ~FtpStreamThreadAssignmentGuard() {
        if (active) {
            ExceptionSink reassign_xsink;
            stream->reassignThread(&reassign_xsink);
            if (reassign_xsink) {
                reassign_xsink.clear();
            }
            qore_sb_adopt_stream(stream);
        }
    }

private:
    StreamBase* stream;
    ExceptionSink* xsink;
    bool active = false;
};

class TmpLocalName {
public:
    DLLLOCAL TmpLocalName(const char* name1, const char* name2) : str(name1) {
        if (!name1) {
            tmp_str = q_basename(name2);
        }
    }

    DLLLOCAL ~TmpLocalName() {
        if (tmp_str) {
            free(tmp_str);
        }
    }

    DLLLOCAL const char* operator*() const {
        return str ? str : tmp_str;
    }

    DLLLOCAL void discard() {
        if (tmp_str) {
            free(tmp_str);
            tmp_str = nullptr;
        }
    }

private:
    const char* str;
    char* tmp_str = nullptr;
};

class FtpLocalTempPath {
public:
    DLLLOCAL FtpLocalTempPath(const char* final_path)
            : path("%s.qore-ftp-tmp.%ld.%d.%llu", final_path, (long)getpid(), q_gettid(),
                ftp_get_tmp_seq.fetch_add(1, std::memory_order_relaxed) + 1) {
    }

    DLLLOCAL ~FtpLocalTempPath() {
        cleanup();
    }

    DLLLOCAL const char* c_str() const {
        return path.c_str();
    }

    DLLLOCAL void activate() {
        active = true;
    }

    DLLLOCAL void cleanup() {
        if (!active) {
            return;
        }
        active = false;
        if (::unlink(path.c_str()) && errno != ENOENT) {
            printd(5, "FtpLocalTempPath::cleanup() unlink('%s') failed: %s\n", path.c_str(), strerror(errno));
        }
    }

private:
    QoreStringMaker path;
    bool active = false;
};

class FtpResp {
public:
    DLLLOCAL FtpResp() {}

    DLLLOCAL FtpResp(QoreStringNode* s) : str(s) {
    }

    DLLLOCAL ~FtpResp() {
        if (str) {
            str->deref();
        }
    }

    DLLLOCAL QoreStringNode* assign(QoreStringNode* s) {
        if (str) {
            str->deref();
        }
        str = s;
        return s;
    }

    DLLLOCAL const char* c_str() {
        return str ? str->c_str() : "";
    }

    DLLLOCAL QoreStringNode* getStr() {
        return str;
    }

private:
    QoreStringNode* str = nullptr;
};

struct qore_ftp_private {
    mutable QoreThreadLock m;
    //! guards the stored event and warning queues and their arguments for the private-data visitor (qore#6948)
    /** A leaf lock: it is taken (with m held) only to change those fields, and by the visitor to read them; it is never
        held across I/O, a call of Qore code, or the release of a value.  m is held while get() writes to a Qore
        OutputStream, so the visitor, which must not wait for a lock that is held while Qore code runs, takes only
        this lock
    */
    mutable QoreThreadLock values_m;
    QoreSocket control, data;
    // A stream callback can read these strings while its caller holds m. Writers take m first,
    // then url_lock. Readers copying a single field take only url_lock. Never call out under it.
    mutable QoreThreadLock url_lock;
    char* host = nullptr,
        *user = nullptr,
        *pass = nullptr,
        *url_path = nullptr;

    int mode = FTP_MODE_UNKNOWN,
        port = DEFAULT_FTP_CONTROL_PORT,
        timeout_ms = 30000,  // 30-second timeout by default
        family = AF_UNSPEC;

    //! The TLS verification mode of the connections; QORE_SSL_VERIFY_MODE_UNSET = the process-wide mode (qore#8721)
    std::atomic<int> ssl_verify_mode{QORE_SSL_VERIFY_MODE_UNSET};

    //! guards ssl_trust_store; a leaf lock, as m is held during a transfer, and the setter must not wait for one
    mutable QoreThreadLock ssl_trust_lock;
    //! The trust store that verifies the server; nullptr = the CA certificates of the process; holds a reference
    QoreSSLTrustStore* ssl_trust_store = nullptr;

    //! The maximum size in bytes of a file or a listing received into memory, 0 = no limit (qore#10296)
    std::atomic<int64> max_response_body_size{0};

    //! The highest value that is used of max_response_body_size, 0 = any; it is only ever lowered (qore#10305)
    std::atomic<int64> max_response_body_size_limit{0};

    //! Returns the maximum size in bytes, which is not higher than its limit; 0 = no limit
    DLLLOCAL int64 getMaxResponseBodySize() const {
        int64 size = max_response_body_size.load(std::memory_order_relaxed);
        int64 limit = max_response_body_size_limit.load(std::memory_order_relaxed);
        return limit && (!size || size > limit) ? limit : size;
    }

    bool control_connected = false,
        loggedin = false,
        secure = false,
        secure_data = false,
        manual_mode = false;

    Queue* event_queue = nullptr;
    QoreValue event_arg;
    bool event_with_data = false;

    Queue* data_event_queue = nullptr;
    QoreValue data_event_arg;
    bool data_event_with_data = false;

    Queue* warning_queue = nullptr;
    QoreValue warning_arg;
    int64 warning_ms = 0,
        warning_bs = 0,
        warning_min_ms = 1000;

    // Async I/O — control channel poll operation (lazy-init)
    QoreObject* ctrl_op_obj = nullptr;
    FtpControlPollOperationPriv* ctrl_op = nullptr;
    std::string async_owner;  //!< per-instance owner for async controller cache

    //! The call of the write() method of the caller's stream; m is held during the call
    FtpStreamCallState stream_call;

    //! Raises an exception and returns -1 if the client is called by the write() method of the stream of its transfer
    /** The connection is used by the transfer, so no other command can be sent, and it cannot be closed
    */
    DLLLOCAL int checkStreamCall(ExceptionSink* xsink) const {
        if (!stream_call.inCall()) {
            return 0;
        }
        xsink->raiseException("FTP-IN-USE-ERROR", "the connection of this FtpClient object is used by the transfer "
            "that writes to the stream that makes this call");
        return -1;
    }

    //! Holds m; a call by the write() method of the stream of a transfer runs under the lock that its thread has
    class Locker {
    public:
        DLLLOCAL explicit Locker(const qore_ftp_private& p) : m(p.stream_call.inCall() ? nullptr : &p.m) {
            if (m) {
                m->lock();
            }
        }

        DLLLOCAL ~Locker() {
            unlock();
        }

        Locker(const Locker&) = delete;
        Locker& operator=(const Locker&) = delete;

        DLLLOCAL void unlock() {
            if (m) {
                m->unlock();
                m = nullptr;
            }
        }

    private:
        QoreThreadLock* m;
    };

    //! Accumulated transfer stats folded from completed data sockets and disconnected async control sockets
    std::atomic<int64> acc_bytes_sent{0};
    std::atomic<int64> acc_bytes_recv{0};
    std::atomic<int64> acc_us_sent{0};
    std::atomic<int64> acc_us_recv{0};

    DLLLOCAL void foldSocketStats(QoreSocketObject* sock) {
        if (!sock) {
            return;
        }
        my_socket_priv* sp = my_socket_priv::getPriv(*sock);
        if (!sp || !sp->socket) {
            return;
        }
        int64 bs = 0, br = 0, us = 0, ur = 0;
        qore_socket_private::get(*sp->socket)->takeTransferStats(bs, br, us, ur);
        if (bs) {
            acc_bytes_sent.fetch_add(bs, std::memory_order_relaxed);
        }
        if (br) {
            acc_bytes_recv.fetch_add(br, std::memory_order_relaxed);
        }
        if (us) {
            acc_us_sent.fetch_add(us, std::memory_order_relaxed);
        }
        if (ur) {
            acc_us_recv.fetch_add(ur, std::memory_order_relaxed);
        }
    }

    struct FtpDataStatsGuard {
        qore_ftp_private* priv;
        FtpDataPollOperationPriv* op;
        int64 start_us;
        DLLLOCAL FtpDataStatsGuard(qore_ftp_private* p, FtpDataPollOperationPriv* o)
                : priv(p), op(o), start_us(q_get_monotonic_us()) {
        }
        DLLLOCAL ~FtpDataStatsGuard() {
            if (priv && op) {
                priv->foldSocketStats(op->getDataSocket());
            }
        }
    };

    //! Closes the control connection unless the transfer reached the point where its final reply is read
    /** While the final reply to a transfer command is pending, the control connection cannot be used further; the
        next operation makes a new connection
    */
    struct FtpPendingReplyGuard {
        qore_ftp_private* priv;
        DLLLOCAL FtpPendingReplyGuard(qore_ftp_private* p) : priv(p) {
        }
        DLLLOCAL ~FtpPendingReplyGuard() {
            if (priv) {
                priv->disconnectIntern();
            }
        }
        FtpPendingReplyGuard(const FtpPendingReplyGuard&) = delete;
        FtpPendingReplyGuard& operator=(const FtpPendingReplyGuard&) = delete;
        DLLLOCAL void dismiss() {
            priv = nullptr;
        }
    };

    DLLLOCAL qore_ftp_private(const QoreString* url, ExceptionSink* xsink) {
        char buf[32];
        snprintf(buf, sizeof(buf), "ftp-%p", (void*)this);
        async_owner = buf;
        if (url) {
            setURLIntern(url, xsink);
        }
    }

    DLLLOCAL qore_ftp_private() {
        char buf[32];
        snprintf(buf, sizeof(buf), "ftp-%p", (void*)this);
        async_owner = buf;
    }

    DLLLOCAL ~qore_ftp_private() {
        assert(!ctrl_op_obj);
        freeUrlFields();
        if (ssl_trust_store) {
            ssl_trust_store->deref();
        }
        ExceptionSink xsink;
        clearStoredEventQueue(&xsink);
        clearStoredDataEventQueue(&xsink);
        clearStoredWarningQueue(&xsink);
    }

    //! releases a stored queue and its argument after values_m, which is held only to take them (qore#6948)
    DLLLOCAL void releaseStoredQueue(Queue*& queue, QoreValue& arg, ExceptionSink* xsink) {
        Queue* old_queue;
        QoreValue old_arg;
        {
            AutoLocker al(values_m);
            old_queue = queue;
            queue = nullptr;
            old_arg = arg;
            arg.clear();
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
        if (old_arg) {
            old_arg.discard(xsink);
        }
    }

    DLLLOCAL void clearStoredEventQueue(ExceptionSink* xsink) {
        releaseStoredQueue(event_queue, event_arg, xsink);
        event_with_data = false;
    }

    DLLLOCAL void clearStoredDataEventQueue(ExceptionSink* xsink) {
        releaseStoredQueue(data_event_queue, data_event_arg, xsink);
        data_event_with_data = false;
    }

    DLLLOCAL void clearStoredWarningQueue(ExceptionSink* xsink) {
        releaseStoredQueue(warning_queue, warning_arg, xsink);
        warning_ms = 0;
        warning_bs = 0;
        warning_min_ms = 1000;
    }

    DLLLOCAL int applyEventQueue(QoreSocketObject* sock, Queue* q, QoreValue& arg, bool with_data,
            ExceptionSink* xsink) {
        if (!sock) {
            return 0;
        }
        if (q) {
            q->ref();
        }
        sock->setEventQueue(xsink, q, arg.refSelf(), with_data);
        return *xsink ? -1 : 0;
    }

    DLLLOCAL int applyWarningQueue(QoreSocketObject* sock, ExceptionSink* xsink) {
        if (!sock) {
            return 0;
        }
        if (!warning_queue) {
            sock->clearWarningQueue(xsink);
            return *xsink ? -1 : 0;
        }
        warning_queue->ref();
        sock->setWarningQueue(xsink, warning_ms, warning_bs, warning_queue, warning_arg.refSelf(), warning_min_ms);
        return *xsink ? -1 : 0;
    }

    DLLLOCAL int applyControlSocketQueues(QoreSocketObject* sock, ExceptionSink* xsink) {
        return applyEventQueue(sock, event_queue, event_arg, event_with_data, xsink)
            || applyWarningQueue(sock, xsink) ? -1 : 0;
    }

    DLLLOCAL int applyDataSocketQueues(QoreSocketObject* sock, ExceptionSink* xsink) {
        return applyEventQueue(sock, data_event_queue, data_event_arg, data_event_with_data, xsink)
            || applyWarningQueue(sock, xsink) ? -1 : 0;
    }

    //! Applies the TLS verification settings to a socket of the client before it is used (qore#8721)
    /** @param sock the socket
        @param data true for a data connection, which is verified for the host of the control connection, as a
        data connection goes to the address given by the server (or, in active mode, comes from the server)
    */
    DLLLOCAL void applySslVerifySettings(QoreSocketObject* sock, bool data) {
        qore_socket_private* sp = qore_socket_private::get(*my_socket_priv::getPriv(*sock)->socket);
        // the socket is not yet used by any other thread
        sp->setSslVerifyMode(ssl_verify_mode.load(std::memory_order_relaxed));
        {
            // the socket takes a reference of its own (qore#10227)
            AutoLocker al(ssl_trust_lock);
            sp->setSslTrustStore(ssl_trust_store);
        }
        if (data && host) {
            sp->ssl_verify_host = host;
        }
    }

    //! Clean up async control op (must be called with ExceptionSink before destructor)
    DLLLOCAL void cleanupAsync(ExceptionSink* xsink) {
        if (ctrl_op_obj) {
            ExceptionSink cleanup_xsink;
            // Cancel our operations from the async controller cache before deref
            ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(&cleanup_xsink), &cleanup_xsink);
            if (!cleanup_xsink && *ctl_obj) {
                ReferenceHolder<AsyncIoControllerPriv> ctl_priv(
                    static_cast<AsyncIoControllerPriv*>(
                        (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, &cleanup_xsink)),
                    &cleanup_xsink);
                if (!cleanup_xsink && *ctl_priv) {
                    SimpleRefHolder<QoreStringNode> owner(new QoreStringNode(async_owner));
                    ctl_priv->cancelByOwner(*owner, &cleanup_xsink);
                }
            }
            if (cleanup_xsink) {
                cleanup_xsink.clear();
            }
            foldSocketStats(getAsyncControlSocketUnlocked());
            ctrl_op = nullptr;
            ctrl_op_obj->deref(&cleanup_xsink);
            if (cleanup_xsink) {
                cleanup_xsink.clear();
            }
            ctrl_op_obj = nullptr;
        }
    }

    DLLLOCAL void cancelAsync(ExceptionSink* xsink) const {
        // This intentionally does not touch ctrl_op / ctrl_op_obj.  It can be
        // called while another thread is blocked in waitForCompletion() holding
        // m; cancelByOwner() delivers onComplete(), wakes that waiter, and lets
        // the normal locked disconnect path clean up ownership afterwards.
        ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(xsink), xsink);
        if (!*xsink && *ctl_obj) {
            ReferenceHolder<AsyncIoControllerPriv> ctl_priv(
                static_cast<AsyncIoControllerPriv*>(
                    (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)),
                xsink);
            if (!*xsink && *ctl_priv) {
                SimpleRefHolder<QoreStringNode> owner(new QoreStringNode(async_owner));
                ctl_priv->cancelByOwner(*owner, xsink);
            }
        }
    }

    DLLLOCAL void setNetworkFamily(int family) {
        this->family = family;
    }

    DLLLOCAL int getNetworkFamily() const {
        return family;
    }

    // Called only at destruction or immediately before replacing all four fields.
    DLLLOCAL void freeUrlFields() {
        free(user);
        free(pass);
        free(host);
        free(url_path);
    }

    DLLLOCAL void setURLIntern(const QoreString* url_arg, ExceptionSink* xsink) {
        // a URL in an encoding whose delimiters are other bytes (EBCDIC, UTF-16) is parsed as text in UTF-8, as its
        // bytes would be read as a host name holding the user information, which the errors of the connection give;
        // a URL in an encoding whose ASCII characters are ASCII bytes is parsed as bytes, so that the user name,
        // password and path are sent with its bytes, as in release 2.2.1 (qore#9022); a URL that is not valid in its
        // encoding is refused without its text
        std::string utf8;
        bool converted;
        if (!q_url_wire_text(*url_arg, utf8, converted, xsink)) {
            if (!*xsink) {
                xsink->raiseException("FTP-URL-ERROR", "URL cannot be parsed: it is not valid in its encoding");
            }
            return;
        }
        QoreString utf8_str(utf8, QCS_UTF8);
        const QoreString* url_str = converted ? &utf8_str : url_arg;
        // a URL with a NUL character would be parsed cut at the NUL character, and a CR or LF in its user name or
        // password would end the USER or PASS command and start another one; it is not shown in the exception, as it
        // can contain a password
        if (q_check_line_text(url_str->c_str(), url_str->size(), "URL", "URLs", "FTP-URL-ERROR", true, xsink)) {
            return;
        }
        ExceptionSink parse_sink;
        QoreURL url(&parse_sink, url_str->c_str(), 0);
        // a URL that the parser refuses is not given in any form, also not with its password masked, as the
        // credentials in it cannot be found reliably; a URL whose text before "://" is not a scheme is refused, and
        // not read as a URL without a scheme, which would connect with plain FTP to the host after the "://"
        // (qore#8959); the parser's message, which gives no text of the URL, says why it is refused (qore#8827)
        if (!url.isValid()) {
            q_raise_url_refused(xsink, "FTP-URL-ERROR", "", parse_sink);
            return;
        }
        assert(!parse_sink);
        if (!url.getHost()) {
            // the URL is the caller's: it is given with its password masked, converted to the default encoding, with
            // a byte that is not valid in its encoding escaped as \xNN (qore#9064)
            QoreString masked(q_mask_url_password(url_str->c_str()), url_str->getEncoding());
            xsink->raiseException("FTP-URL-ERROR", "no hostname given in URL '%s'", qore_msg_text(masked).c_str());
            return;
        }

        // verify protocol
        if (url.getProtocol()) {
            if (!url.getProtocol()->compare("ftps"))
                secure = secure_data = true;
            else if (url.getProtocol()->compare("ftp")) {
                // the protocol is given only if it is a scheme: in the compatibility reading, which takes any text
                // before the first "://" for it, it can hold the user information (qore#8912, qore#8827, qore#8959)
                const QoreString* protocol = url.getProtocol();
                if (QoreUriReference::isValidScheme(protocol->c_str(), protocol->size())) {
                    xsink->raiseException("UNSUPPORTED-PROTOCOL", "'%s' not supported (expected 'ftp' or 'ftps')",
                        protocol->c_str());
                } else {
                    xsink->raiseException("UNSUPPORTED-PROTOCOL", "the protocol of the URL is not a valid scheme "
                        "(expected 'ftp' or 'ftps')");
                }
                return;
            }
        }

        std::string username, password;
        if (q_decode_url_userinfo(url.getUserName(), url_str->getEncoding(), username, false, "FTP-URL-ERROR", xsink)
                || q_decode_url_userinfo(url.getPassword(), url_str->getEncoding(), password, true, "FTP-URL-ERROR",
                    xsink)) {
            return;
        }

        // A rejected URL must leave the previous settings intact.
        AutoLocker fields(url_lock);
        freeUrlFields();
        user = url.getUserName() ? strdup(username.c_str()) : nullptr;
        pass = url.getPassword() ? strdup(password.c_str()) : nullptr;
        host = url.take_host();
        url_path = url.take_path();
        // set port
        port = url.getPort() ? url.getPort() : DEFAULT_FTP_CONTROL_PORT;
    }

    DLLLOCAL QoreHashNode* getControlPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
        Locker al(*this);
        if (ctrl_op && ctrl_op->getControlSocket()) {
            return ctrl_op->getControlSocket()->getPeerInfo(xsink, host_lookup);
        }
        return control.getPeerInfo(xsink, host_lookup);
    }

    DLLLOCAL QoreHashNode* getDataPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
        Locker al(*this);
        return data.getPeerInfo(xsink, host_lookup);
    }

    DLLLOCAL QoreHashNode* getControlSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
        Locker al(*this);
        return getControlSocketInfoUnlocked(xsink, host_lookup);
    }

    DLLLOCAL QoreHashNode* getControlSocketInfoUnlocked(ExceptionSink* xsink, bool host_lookup) const {
        if (ctrl_op && ctrl_op->getControlSocket()) {
            return ctrl_op->getControlSocket()->getSocketInfo(xsink, host_lookup);
        }
        return control.getSocketInfo(xsink, host_lookup);
    }

    DLLLOCAL QoreHashNode* getDataSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
        Locker al(*this);
        return data.getSocketInfo(xsink, host_lookup);
    }

    DLLLOCAL const char* getSSLCipherName() const {
        Locker al(*this);
        QoreSocketObject* sock = getAsyncControlSocketUnlocked();
        return sock ? sock->getSSLCipherName() : control.getSSLCipherName();
    }

    DLLLOCAL const char* getSSLCipherVersion() const {
        Locker al(*this);
        QoreSocketObject* sock = getAsyncControlSocketUnlocked();
        return sock ? sock->getSSLCipherVersion() : control.getSSLCipherVersion();
    }

    DLLLOCAL long verifyPeerCertificate() const {
        Locker al(*this);
        QoreSocketObject* sock = getAsyncControlSocketUnlocked();
        return sock ? sock->verifyPeerCertificate() : control.verifyPeerCertificate();
    }

    DLLLOCAL long verifyPeerCertificate(ExceptionSink* xsink) const {
        Locker al(*this);
        QoreSocketObject* sock = getAsyncControlSocketUnlocked();
        return sock ? qore_socket_object_private(sock).verifyPeerCertificate(xsink)
            : qore_socket_ops(control).verifyPeerCertificate(xsink);
    }

    DLLLOCAL bool isControlConnectedUnlocked() const {
        return ctrl_op && ctrl_op->isReady();
    }

    DLLLOCAL QoreSocketObject* getAsyncControlSocketUnlocked() const {
        return ctrl_op ? ctrl_op->getControlSocket() : nullptr;
    }

    DLLLOCAL void setControlEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
        Locker al(*this);
        clearStoredEventQueue(xsink);
        {
            AutoLocker vl(values_m);
            event_queue = q;
            event_arg = arg;
        }
        event_with_data = with_data;
        if (event_queue) {
            event_queue->ref();
        }
        qore_socket_ops(control).setEventQueue(xsink, event_queue, event_arg.refSelf(), event_with_data);
        if (*xsink) {
            return;
        }
        applyEventQueue(getAsyncControlSocketUnlocked(), event_queue, event_arg, event_with_data, xsink);
    }

    DLLLOCAL void setDataEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
        Locker al(*this);
        clearStoredDataEventQueue(xsink);
        {
            AutoLocker vl(values_m);
            data_event_queue = q;
            data_event_arg = arg;
        }
        data_event_with_data = with_data;
        if (data_event_queue) {
            data_event_queue->ref();
        }
        qore_socket_ops(data).setEventQueue(xsink, data_event_queue, data_event_arg.refSelf(), data_event_with_data);
    }

    DLLLOCAL void setEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
        Locker al(*this);
        clearStoredEventQueue(xsink);
        clearStoredDataEventQueue(xsink);
        {
            AutoLocker vl(values_m);
            event_queue = q;
            event_arg = arg;
            if (event_queue) {
                event_queue->ref();
                data_event_queue = event_queue;
                data_event_arg = event_arg.refSelf();
            }
        }
        event_with_data = with_data;
        if (event_queue) {
            data_event_with_data = with_data;
        }

        if (event_queue) {
            event_queue->ref();
        }
        qore_socket_ops(control).setEventQueue(xsink, event_queue, event_arg.refSelf(), event_with_data);
        if (*xsink) {
            return;
        }
        if (event_queue) {
            event_queue->ref();
        }
        qore_socket_ops(data).setEventQueue(xsink, event_queue, event_arg.refSelf(), event_with_data);
        if (*xsink) {
            return;
        }
        applyEventQueue(getAsyncControlSocketUnlocked(), event_queue, event_arg, event_with_data, xsink);
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) {
        if (stream_call.inCall()) {
            // the transfer uses the sockets until it ends: it then raises an exception and closes the connections, and
            // the end of its reference to this object releases the rest
            stream_call.deleted = true;
            return;
        }
        Locker al(*this);
        cleanupAsync(xsink);
        if (qore_socket_ops(data).getQueue() && (qore_socket_ops(data).getQueue() == qore_socket_ops(control).getQueue())) {
            // make sure only one close event is pushed on the queue
            data.cleanup(xsink);
            qore_socket_ops(control).setEventQueue(xsink, nullptr, QoreValue(), false);
            return;
        }

        data.cleanup(xsink);
        control.cleanup(xsink);
    }

    // unlocked
    DLLLOCAL int checkConnectedUnlocked(ExceptionSink* xsink) {
        // Single chokepoint — every public sync FtpClient entry point routes
        // through this helper before touching the control/data sockets, so
        // one assert here catches any I/O-thread misuse at the FtpClient API
        // level with a clear class name in the error message.
        SocketSyncPoll::assertNotOnIoThread("FtpClient", "ftp", xsink);
        if (checkStreamCall(xsink)) {
            return -1;
        }
        return (!loggedin || !isControlConnectedUnlocked()) && connectUnlocked(xsink) ? -1 : 0;
    }

    DLLLOCAL void disconnectIntern() {
        ExceptionSink cleanup_xsink;
        cleanupAsync(&cleanup_xsink);
        control.close();
        control_connected = false;
        if (!manual_mode) {
            mode = FTP_MODE_UNKNOWN;
        }
        data.close();
        loggedin = false;
    }

    DLLLOCAL int connect(ExceptionSink* xsink) {
        SocketSyncPoll::assertNotOnIoThread("FtpClient", "connect", xsink);
        if (checkStreamCall(xsink)) {
            return -1;
        }
        Locker sl(*this);
        return connectUnlocked(xsink);
    }

    // unlocked
    DLLLOCAL QoreStringNode* sendMsg(int &code, const char* cmd, const char* arg, ExceptionSink* xsink) {
        return sendMsgAsyncBlocking(code, cmd, arg, xsink);
    }

    //! Async connect: creates FtpControlPollOperation and executes it on the controller
    DLLLOCAL int connectAsyncBlocking(ExceptionSink* xsink) {
        disconnectIntern();
        if (!host) {
            xsink->raiseException("FTP-CONNECT-ERROR", "no hostname set");
            return -1;
        }

        // Create FtpControlPollOperation — this creates the socket and starts the connect
        // We need to create the QoreObject + priv manually from C++.
        //
        // Refcount plan: new=1 (consumed below by `new QoreObject(QC_SOCKET...)`
        // which takes ownership of the priv); +1 ref here for the connect op.
        QoreSocketObject* sock_priv = new QoreSocketObject;
        if (applyControlSocketQueues(sock_priv, xsink)) {
            sock_priv->deref(xsink);
            return -1;
        }
        applySslVerifySettings(sock_priv, false);

        QoreStringMaker target("%s:%d", host, port);
        sock_priv->ref();  // ref for connect op
        SocketConnectPollOperation* connect_op = new SocketConnectPollOperation(xsink,
            false, target.c_str(), sock_priv, true);
        if (*xsink) {
            connect_op->deref(xsink);
            sock_priv->deref(xsink);
            return -1;
        }

        // Create QoreObject wrapper for the poll operation
        ctrl_op_obj = new QoreObject(QC_FTPCONTROLPOLLOPERATION, getProgram());
        // Set sock member (takes over the reference of the object, also if it raises an exception)
        qore_poll_op_set_member(ctrl_op_obj, "sock", new QoreObject(QC_SOCKET, getProgram(), sock_priv), xsink);
        if (*xsink) {
            connect_op->deref(xsink);
            ctrl_op_obj->deref(xsink);
            ctrl_op_obj = nullptr;
            return -1;
        }
        qore_poll_op_set_member(ctrl_op_obj, "goal", new QoreStringNode("ftp-login"), xsink);
        if (*xsink) {
            connect_op->deref(xsink);
            ctrl_op_obj->deref(xsink);
            ctrl_op_obj = nullptr;
            return -1;
        }

        // Create C++ priv and set it on the QoreObject
        ctrl_op = new FtpControlPollOperationPriv(ctrl_op_obj, sock_priv, connect_op,
            secure, secure_data,
            user ? user : nullptr,
            pass ? pass : nullptr);
        ctrl_op_obj->setPrivate(CID_FTPCONTROLPOLLOPERATION, ctrl_op);
        // Set self on the connect op so it can create poll info
        connect_op->setSelf(ctrl_op_obj);

        int64 start_us = q_get_monotonic_us();
        ReferenceHolder<QoreHashNode> result(
            ctrl_op->execOnController(xsink, async_owner.c_str(), timeout_ms, true), xsink);
        const char* login_op = ctrl_op->isConnecting() ? "connect" : "recv";
        if (*xsink || qore_ftp_check_controller_result(*result, "FTP login", xsink,
                ctrl_op->getControlSocket(), login_op, start_us)) {
            cleanupAsync(xsink);
            return -1;
        }

        if (ctrl_op->isClosed()) {
            xsink->raiseException("FTP-CONNECT-ERROR", "FTP connection closed during login");
            cleanupAsync(xsink);
            return -1;
        }
        if (!ctrl_op->isReady()) {
            xsink->raiseException("FTP-CONNECT-ERROR", "FTP login did not complete");
            cleanupAsync(xsink);
            return -1;
        }

        loggedin = true;
        control_connected = true;
        return 0;
    }

    //! Async sendMsg: submits command via async poll op, blocks for response
    DLLLOCAL QoreStringNode* sendMsgAsyncBlocking(int& code, const char* cmd, const char* arg,
            ExceptionSink* xsink) {
        if (!ctrl_op || !ctrl_op->isReady()) {
            xsink->raiseException("FTP-SEND-ERROR", "not connected (async)");
            return nullptr;
        }

        ctrl_op->submitCommand(cmd, arg, xsink);
        if (*xsink) {
            return nullptr;
        }

        int64 start_us = q_get_monotonic_us();
        ReferenceHolder<QoreHashNode> result(
            ctrl_op->execOnController(xsink, async_owner.c_str(), timeout_ms, true), xsink);
        if (*xsink || qore_ftp_check_controller_result(*result, "FTP command", xsink,
                ctrl_op->getControlSocket(), "recv", start_us)) {
            return nullptr;
        }

        code = ctrl_op->getLastResponseCode();
        // Get the response text from getOutput()
        ValueHolder output(ctrl_op->getOutput(), xsink);
        if (output->getType() == NT_HASH) {
            QoreHashNode* h = output->get<QoreHashNode>();
            QoreValue msg = h->getKeyValue("message");
            if (msg.getType() == NT_STRING) {
                QoreStringNodeValueHelper str(msg);
                return str.getReferencedValue();
            }
        }
        return new QoreStringNode("");
    }

    //! Read a response from the control channel without sending a command (async)
    DLLLOCAL QoreStringNode* recvResponseAsyncBlocking(int& code, ExceptionSink* xsink) {
        if (!ctrl_op || !ctrl_op->isReady()) {
            xsink->raiseException("FTP-RECEIVE-ERROR", "not connected (async)");
            return nullptr;
        }
        ctrl_op->submitRecvResponse(xsink);
        if (*xsink) {
            return nullptr;
        }
        int64 start_us = q_get_monotonic_us();
        ReferenceHolder<QoreHashNode> result(
            ctrl_op->execOnController(xsink, async_owner.c_str(), timeout_ms, true), xsink);
        if (*xsink || qore_ftp_check_controller_result(*result, "FTP response receive", xsink,
                ctrl_op->getControlSocket(), "recv", start_us)) {
            return nullptr;
        }
        code = ctrl_op->getLastResponseCode();
        ValueHolder output(ctrl_op->getOutput(), xsink);
        if (output->getType() == NT_HASH) {
            QoreHashNode* h = output->get<QoreHashNode>();
            QoreValue msg = h->getKeyValue("message");
            if (msg.getType() == NT_STRING) {
                QoreStringNodeValueHelper str(msg);
                return str.getReferencedValue();
            }
        }
        return new QoreStringNode("");
    }

    //! Create a FtpDataPollOperation and submit it to the async controller
    /** Returns the data op priv, the operation object, and the controller result
        queue. Does NOT block — the caller must send the transfer command
        (RETR/STOR/LIST) on the control channel and then wait on the queue.

        The function takes over the reference of send_data in every case, also if it raises an exception and returns
        nullptr; the callers keep their references of the streams.
    */
    DLLLOCAL FtpDataPollOperationPriv* createAndSubmitDataOp(
            const char* data_host, int data_port, bool recv_mode,
            BinaryNode* send_data, InputStream* send_input_stream, OutputStream* recv_output_stream,
            QoreObject*& data_op_obj_out,
            QoreObject*& data_queue_obj_out,
            ExceptionSink* xsink) {
        // released here until the operation takes it over
        SimpleRefHolder<BinaryNode> send_data_holder(send_data);
        // Create data socket.
        // Refcount plan: new=1 (consumed below by `new QoreObject(QC_SOCKET...)`
        // which takes ownership of the priv); +1 ref here for the connect op.
        QoreSocketObject* dsock = new QoreSocketObject;
        if (applyDataSocketQueues(dsock, xsink)) {
            dsock->deref(xsink);
            return nullptr;
        }
        applySslVerifySettings(dsock, true);

        QoreStringMaker dtarget("%s:%d", data_host, data_port);
        dsock->ref();  // for connect op
        SocketConnectPollOperation* dconnect = new SocketConnectPollOperation(xsink,
            false, dtarget.c_str(), dsock, true);
        if (*xsink) {
            dconnect->deref(xsink);
            dsock->deref(xsink);
            return nullptr;
        }

        // Create QoreObject for the data poll op
        QoreObject* dop_obj = new QoreObject(QC_FTPDATAPOLLOPERATION, getProgram());
        QoreObject* dsock_obj = new QoreObject(QC_SOCKET, getProgram(), dsock);
        // takes over the reference of the object, also if it raises an exception
        qore_poll_op_set_member(dop_obj, "sock", dsock_obj, xsink);
        if (*xsink) {
            dconnect->deref(xsink);
            dop_obj->deref(xsink);
            return nullptr;
        }
        qore_poll_op_set_member(dop_obj, "goal",
            new QoreStringNode(recv_mode ? "ftp-data-recv" : "ftp-data-send"), xsink);
        if (*xsink) {
            dconnect->deref(xsink);
            dop_obj->deref(xsink);
            return nullptr;
        }

        FtpDataPollOperationPriv* dop;
        if (recv_mode) {
            if (recv_output_stream) {
                recv_output_stream->ref();
                dop = new FtpDataPollOperationPriv(dop_obj, dsock, dconnect, secure_data, recv_output_stream);
            } else {
                dop = new FtpDataPollOperationPriv(dop_obj, dsock, dconnect, secure_data,
                    getMaxResponseBodySize());
            }
        } else if (send_input_stream) {
            send_input_stream->ref();
            dop = new FtpDataPollOperationPriv(dop_obj, dsock, dconnect, secure_data, send_input_stream);
        } else {
            // takes over the data when it stores them
            dop = new FtpDataPollOperationPriv(dop_obj, dsock, dconnect, secure_data, send_data_holder);
        }
        dop_obj->setPrivate(CID_FTPDATAPOLLOPERATION, dop);
        // Set self on the connect op so it can create poll info
        dconnect->setSelf(dop_obj);

        // Submit to controller (non-blocking — starts connect immediately).
        // The returned queue is the sync caller's completion handle.
        QoreObject* queue_obj = dop->submitToController(xsink, async_owner.c_str(), timeout_ms, false);
        if (*xsink || !queue_obj) {
            if (!*xsink) {
                xsink->raiseException("FTP-DATA-ERROR", "failed to submit data operation to AsyncIoController");
            }
            dop_obj->deref(xsink);
            return nullptr;
        }

        data_op_obj_out = dop_obj;
        data_queue_obj_out = queue_obj;
        return dop;
    }

    //! Parse EPSV response "229 ... (|||port|)" → returns data port, or -1 on error
    DLLLOCAL int parseEpsvResponse(const char* resp, ExceptionSink* xsink) {
        const char* s = strstr(resp, "|||");
        if (!s) {
            xsink->raiseException("FTP-RESPONSE-ERROR", "cannot find port in EPSV response: %s",
                qore_msg_text(resp).c_str());
            return -1;
        }
        s += 3;
        const char* end = strchr(s, '|');
        if (!end) {
            xsink->raiseException("FTP-RESPONSE-ERROR", "cannot find port in EPSV response: %s",
                qore_msg_text(resp).c_str());
            return -1;
        }
        return atoi(s);
    }

    //! Parse PASV response "227 ... (h1,h2,h3,h4,p1,p2)" → fills host/port
    DLLLOCAL int parsePasvResponse(const char* resp, std::string& data_host_out,
            int& data_port_out, ExceptionSink* xsink) {
        const char* s = strstr(resp, "(");
        if (!s) {
            xsink->raiseException("FTP-RESPONSE-ERROR", "cannot parse PASV response: %s",
                qore_msg_text(resp).c_str());
            return -1;
        }
        int num[5];
        s++;
        for (int i = 0; i < 5; i++) {
            const char* comma = strchr(s, ',');
            if (!comma) {
                xsink->raiseException("FTP-RESPONSE-ERROR", "cannot parse PASV response: %s",
                    qore_msg_text(resp).c_str());
                return -1;
            }
            num[i] = atoi(s);
            s = comma + 1;
        }
        data_port_out = (num[4] << 8) + atoi(s);
        char buf[32];
        snprintf(buf, sizeof(buf), "%d.%d.%d.%d", num[0], num[1], num[2], num[3]);
        data_host_out = buf;
        return 0;
    }

    //! Negotiate data channel: sends EPSV/PASV via async, returns host+port
    DLLLOCAL int negotiateDataChannelAsync(std::string& data_host_out,
            int& data_port_out, ExceptionSink* xsink) {
        int code;
        // Try EPSV first (unless mode is forced)
        if (mode == FTP_MODE_UNKNOWN || mode == FTP_MODE_EPSV) {
            QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "EPSV", nullptr, xsink));
            if (*xsink) {
                return -1;
            }
            if ((code / 100) == 2) {
                int dp = parseEpsvResponse(resp->c_str(), xsink);
                if (*xsink) {
                    return -1;
                }
                data_host_out = host;
                data_port_out = dp;
                mode = FTP_MODE_EPSV;
                return 0;
            }
            // EPSV failed — if it was forced, error out
            if (mode == FTP_MODE_EPSV) {
                xsink->raiseException("FTP-CONNECT-ERROR",
                    "EPSV failed: %s", qore_ftp_reply_text(*resp).c_str());
                return -1;
            }
        }
        // Try PASV
        if (mode == FTP_MODE_UNKNOWN || mode == FTP_MODE_PASV) {
            QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "PASV", nullptr, xsink));
            if (*xsink) {
                return -1;
            }
            if ((code / 100) != 2) {
                xsink->raiseException("FTP-CONNECT-ERROR",
                    "PASV failed: %s", qore_ftp_reply_text(*resp).c_str());
                return -1;
            }
            if (parsePasvResponse(resp->c_str(), data_host_out, data_port_out, xsink)) {
                return -1;
            }
            mode = FTP_MODE_PASV;
            return 0;
        }
        // PORT mode: handled separately via portTransferAsyncBlocking
        xsink->raiseException("FTP-CONNECT-ERROR",
            "PORT mode must use portTransferAsyncBlocking directly");
        return -1;
    }

    //! PORT mode async data transfer: bind+listen+PORT+accept+transfer, all non-blocking
    /** @param transfer_cmd "RETR", "STOR", or "LIST"/"NLST"
        @param transfer_arg command argument (file path)
        @param send_data_ptr data to send (for STOR), nullptr for stream send or recv
        @param send_len length of data to send
        @param send_input_stream input stream to send (for STOR), nullptr otherwise
        @param recv_output_stream output stream to receive into, nullptr otherwise
        @param recv_output receives downloaded data (for RETR/LIST), nullptr for send or output stream receive
        @param restart_offset the restart offset of a RETR transfer
        @param relay the relay that \a recv_output_stream is, if the data is relayed to \a relay_target
        @param relay_target the stream written in this thread with the data relayed, if any
        @return 0 on success, -1 on error
    */
    DLLLOCAL int portTransferAsyncBlocking(const char* transfer_cmd, const char* transfer_arg,
            const void* send_data_ptr, size_t send_len, InputStream* send_input_stream,
            OutputStream* recv_output_stream,
            BinaryNode** recv_output, ExceptionSink* xsink, int64 restart_offset = 0,
            FtpRelayOutputStream* relay = nullptr, OutputStream* relay_target = nullptr) {
        // 1. Get local interface address from the async control socket
        ReferenceHolder<QoreHashNode> ctrl_info(getControlSocketInfoUnlocked(xsink, false), xsink);
        if (*xsink) {
            return -1;
        }
        if (!ctrl_info) {
            xsink->raiseException("FTP-CONNECT-ERROR", "cannot determine local interface address");
            return -1;
        }
        QoreValue family_value = ctrl_info->getKeyValue("family");
        QoreValue address_value = ctrl_info->getKeyValue("address");
        if (family_value.getType() != NT_INT || family_value.getAsBigInt() != AF_INET
                || address_value.getType() != NT_STRING) {
            xsink->raiseException("FTP-CONNECT-ERROR",
                "cannot determine IPv4 local interface address for PORT mode");
            return -1;
        }
        // note: the address can be held in inline short string storage, which has no QoreStringNode;
        // the helper must stay in scope for as long as "ifname_buf" is used below
        QoreStringDataHelper address_data(address_value);
        const char* ifname_buf = address_data.c_str();

        // 2. Create a fresh QoreSocketObject for listening, bind + listen.
        // Refcount plan: new=1 (consumed below by `new QoreObject(QC_SOCKET...)`
        // which takes ownership of the priv); +1 ref for the accept op added
        // further down right before SocketAcceptPollOperation creation.
        QoreSocketObject* listen_sock = new QoreSocketObject;
        if (applyDataSocketQueues(listen_sock, xsink)) {
            listen_sock->deref(xsink);
            return -1;
        }
        // the accepted data connection takes the TLS verification settings of the listening socket
        applySslVerifySettings(listen_sock, true);
        // Bind on the control connection's local IPv4 interface, ephemeral port
        if (listen_sock->bindINET(ifname_buf, "0", true, Q_AF_INET, Q_SOCK_STREAM, 0, xsink)) {
            listen_sock->deref(xsink);
            return -1;
        }
        int dataport = listen_sock->getPort();
        char ifname[80];
        strncpy(ifname, ifname_buf, sizeof(ifname) - 1);
        ifname[sizeof(ifname) - 1] = '\0';
        if (listen_sock->listen(5)) {
            listen_sock->deref(xsink);
            return -1;
        }

        // Wrap in QoreObject for async controller
        QoreObject* listen_obj = new QoreObject(QC_SOCKET, getProgram(), listen_sock);
        ReferenceHolder<QoreObject> listen_holder(listen_obj, xsink);

        // 3. Create FtpPortAcceptPollOperation and submit to controller FIRST
        //    (must be polling before RETR triggers the server's connect-back)
        listen_sock->ref();  // ref for SocketAcceptPollOperation
        SocketAcceptPollOperation* raw_accept = new SocketAcceptPollOperation(xsink, listen_sock);
        if (*xsink) {
            raw_accept->deref(xsink);
            return -1;
        }

        // Create FtpPortAcceptPollOperation (composite: accept + optional SSL)
        QoreObject* accept_op_obj = new QoreObject(QC_FTPPORTACCEPTPOLLOPERATION, getProgram());
        listen_obj->ref();
        qore_poll_op_set_member(accept_op_obj, "sock", listen_obj, xsink);
        qore_poll_op_set_member(accept_op_obj, "goal", new QoreStringNode("ftp-port-accept"), xsink);
        if (*xsink) {
            raw_accept->deref(xsink);
            accept_op_obj->deref(xsink);
            return -1;
        }
        FtpPortAcceptPollOperationPriv* accept_priv = new FtpPortAcceptPollOperationPriv(
            accept_op_obj, raw_accept, listen_sock, secure_data);
        accept_op_obj->setPrivate(CID_FTPPORTACCEPTPOLLOPERATION, accept_priv);
        raw_accept->setSelf(accept_op_obj);
        ReferenceHolder<QoreObject> accept_holder(accept_op_obj, xsink);

        // Submit accept op to controller (non-blocking — starts polling listener fd)
        ReferenceHolder<QoreObject> accept_queue(
            accept_priv->submitToController(xsink, async_owner.c_str(), timeout_ms, false), xsink);
        if (*xsink || !accept_queue) {
            if (!*xsink) {
                xsink->raiseException("FTP-CONNECT-ERROR", "failed to submit PORT accept operation");
            }
            return -1;
        }

        // 4. Now send PORT command (server learns where to connect)
        char ifcopy[80];
        strncpy(ifcopy, ifname, sizeof(ifcopy) - 1);
        ifcopy[sizeof(ifcopy) - 1] = '\0';
        for (int i = 0; ifcopy[i]; i++) {
            if (ifcopy[i] == '.') {
                ifcopy[i] = ',';
            }
        }
        QoreString pconn;
        pconn.sprintf("%s,%d,%d", ifcopy, dataport >> 8, dataport & 255);
        int code;
        QoreStringNodeHolder mr(sendMsgAsyncBlocking(code, "PORT", pconn.c_str(), xsink));
        if (*xsink || (code / 100) != 2) {
            qore_ftp_cancel_and_close_controller_socket(accept_priv->getListenerSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-CONNECT-ERROR",
                    "PORT command failed: %s", qore_ftp_reply_text(*mr).c_str());
            }
            return -1;
        }

        // the restart offset must be sent immediately before the transfer command
        if (restart_offset > 0 && sendRestartAsyncBlocking(restart_offset, xsink)) {
            return -1;
        }

        // 5. Send transfer command — triggers server connect-back to our PORT
        mr = sendMsgAsyncBlocking(code, transfer_cmd, transfer_arg, xsink);
        if (*xsink || (code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(accept_priv->getListenerSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-DATA-ERROR",
                    "%s failed: %s", transfer_cmd, qore_ftp_reply_text(*mr).c_str());
            }
            return -1;
        }

        // the final reply to the transfer command is pending from here on
        FtpPendingReplyGuard pending_reply(this);

        // 6. Block until accept (+ optional SSL) completes
        if (qore_ftp_wait_controller_queue(*accept_queue, "FTP PORT accept", xsink)) {
            qore_ftp_cancel_and_close_controller_socket(accept_priv->getListenerSocket());
            return -1;
        }

        // 7. Get accepted socket
        ValueHolder accepted_val(accept_priv->getOutput(), xsink);
        if (accepted_val->getType() != NT_OBJECT) {
            xsink->raiseException("FTP-CONNECT-ERROR", "PORT accept did not return a socket");
            return -1;
        }
        QoreObject* accepted_obj = accepted_val->get<QoreObject>();
        // getReferencedPrivateData returns the priv with a +1 ref.  Wrap in
        // a SimpleRefHolder so we own the release on every exit path: the
        // FtpDataPollOperationPriv ctor stores `data_sock` as a raw pointer
        // without ref/deref, and the underlying priv is also kept alive by
        // the "sock" member QoreObject for as long as data_op_obj exists, so
        // it is safe to release our local ref here once the priv is adopted.
        SimpleRefHolder<QoreSocketObject> accepted_sock_holder(
            static_cast<QoreSocketObject*>(
                 accepted_obj->getReferencedPrivateData(CID_SOCKET, xsink)));
        QoreSocketObject* accepted_sock = *accepted_sock_holder;
        if (*xsink || !accepted_sock) {
            if (!*xsink) {
                xsink->raiseException("FTP-CONNECT-ERROR", "failed to get accepted socket");
            }
            return -1;
        }
        if (applyDataSocketQueues(accepted_sock, xsink)) {
            return -1;
        }

        // 8. Create FtpDataPollOperation with adopt-socket constructor.
        ReferenceHolder<QoreObject> data_op_obj(new QoreObject(QC_FTPDATAPOLLOPERATION, getProgram()), xsink);
        accepted_obj->ref();
        qore_poll_op_set_member(*data_op_obj, "sock", accepted_obj, xsink);
        bool recv_mode = recv_output || recv_output_stream;
        qore_poll_op_set_member(*data_op_obj, "goal",
            new QoreStringNode(recv_mode ? "ftp-data-recv" : "ftp-data-send"), xsink);
        if (*xsink) {
            return -1;
        }

        // with PROT P, the accept operation has made the TLS connection already
        FtpDataPollOperationPriv* data_op;
        if (send_input_stream) {
            send_input_stream->ref();
            data_op = new FtpDataPollOperationPriv(*data_op_obj, accepted_sock,
                false, send_input_stream);
        } else if (!recv_mode) {
            SimpleRefHolder<BinaryNode> send_bin(new BinaryNode);
            if (send_len) {
                try {
                    send_bin->append(send_data_ptr, send_len);
                } catch (const std::bad_alloc&) {
                    // the accepted connection is closed with its objects, so that the server is told at once
                    qore_raise_allocation_failure(xsink, "FTP data operation");
                    return -1;
                }
            }
            data_op = new FtpDataPollOperationPriv(*data_op_obj, accepted_sock,
                false, send_bin);
        } else if (recv_output_stream) {
            recv_output_stream->ref();
            data_op = new FtpDataPollOperationPriv(*data_op_obj, accepted_sock,
                false, recv_output_stream);
        } else {
            data_op = new FtpDataPollOperationPriv(*data_op_obj, accepted_sock,
                false, true, getMaxResponseBodySize());
        }
        data_op_obj->setPrivate(CID_FTPDATAPOLLOPERATION, data_op);
        FtpDataStatsGuard data_stats_guard(this, data_op);

        // Submit data transfer to controller and block
        ReferenceHolder<QoreObject> data_queue(
            data_op->submitToController(xsink, async_owner.c_str(), timeout_ms, false), xsink);
        if (*xsink || !data_queue) {
            if (!*xsink) {
                xsink->raiseException("FTP-DATA-ERROR", "failed to submit PORT data operation");
            }
            return -1;
        }
        if (relay && relay->setQueue(*data_queue, xsink)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            return -1;
        }
        const char* port_op = recv_mode ? "recv" : "send";
        if (relay
            ? qore_ftp_wait_controller_queue_relay(*data_queue, relay_target, stream_call, "FTP PORT data transfer",
                xsink,
                data_op->getDataSocket(), port_op, data_stats_guard.start_us)
            : qore_ftp_wait_controller_queue(*data_queue, "FTP PORT data transfer", xsink,
                data_op->getDataSocket(), port_op, data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            return -1;
        }

        // 9. Get received data; the caller gets it only if the final reply is a success
        SimpleRefHolder<BinaryNode> received;
        if (recv_output) {
            ValueHolder result(qore_sb_adopted(data_op->getOutput()), xsink);
            if (result->getType() == NT_BINARY) {
                received = result.release().get<BinaryNode>();
            } else {
                received = new BinaryNode;
            }
        }

        // 10. Read 226 completion response
        pending_reply.dismiss();
        mr = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return -1;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-DATA-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*mr).c_str());
            return -1;
        }
        if (recv_output) {
            *recv_output = received.release();
        }
        return 0;
    }

    //! Async GET: download a file via async I/O controller
    DLLLOCAL BinaryNode* getAsyncBlocking(const char* remotepath, ExceptionSink* xsink) {
        // 1. TYPE I (binary mode)
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "TYPE", "I", xsink));
        if (*xsink || (code / 100) != 2) {
            if (!*xsink) {
                xsink->raiseException("FTP-ERROR", "TYPE I failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return nullptr;
        }

        // PORT mode: use dedicated PORT transfer flow
        if (mode == FTP_MODE_PORT) {
            BinaryNode* output = nullptr;
            if (portTransferAsyncBlocking("RETR", remotepath, nullptr, 0, nullptr, nullptr, &output, xsink)) {
                return nullptr;
            }
            return output ? output : new BinaryNode;
        }

        // 2. Negotiate data channel (EPSV/PASV)
        std::string dhost;
        int dport;
        if (negotiateDataChannelAsync(dhost, dport, xsink)) {
            return nullptr;
        }

        // 3. Create and submit data receive op (non-blocking — starts connecting)
        QoreObject* data_op_obj = nullptr;
        QoreObject* data_queue_obj = nullptr;
        FtpDataPollOperationPriv* data_op = createAndSubmitDataOp(
            dhost.c_str(), dport, true, nullptr, nullptr, nullptr, data_op_obj, data_queue_obj, xsink);
        if (!data_op) {
            return nullptr;
        }
        ReferenceHolder<QoreObject> data_op_holder(data_op_obj, xsink);
        FtpDataStatsGuard data_stats_guard(this, data_op);
        ReferenceHolder<QoreObject> data_queue_holder(data_queue_obj, xsink);

        // 4. RETR command on control channel
        resp = sendMsgAsyncBlocking(code, "RETR", remotepath, xsink);
        if (*xsink || (code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-GET-ERROR",
                    "RETR failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return nullptr;
        }

        // 5. Wait for data transfer to complete
        if (qore_ftp_wait_controller_queue(*data_queue_holder, "FTP data transfer", xsink,
                data_op->getDataSocket(), "recv", data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            // the reply to the transfer command is still pending, so the control connection cannot be used
            // further; the next operation makes a new connection
            disconnectIntern();
            return nullptr;
        }

        // 6. Get received data
        ValueHolder result(qore_sb_adopted(data_op->getOutput()), xsink);

        // 7. Read 226 completion response
        resp = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return nullptr;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-GET-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*resp).c_str());
            return nullptr;
        }

        if (result->getType() == NT_BINARY) {
            return result.release().get<BinaryNode>();
        }
        return new BinaryNode;
    }

    //! Async GET: download a file to an OutputStream via async I/O controller
    //! Sends the REST command for the next transfer command; the server must reply with 350
    DLLLOCAL int sendRestartAsyncBlocking(int64 offset, ExceptionSink* xsink) {
        QoreStringMaker arg("%lld", (long long)offset);
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "REST", arg.c_str(), xsink));
        if (*xsink) {
            return -1;
        }
        if (code != 350) {
            xsink->raiseException("FTP-RESTART-ERROR", "the server cannot restart the transfer at offset %lld: %s",
                (long long)offset, qore_ftp_reply_text(*resp).c_str());
            return -1;
        }
        return 0;
    }

    //! Returns the size of a remote file with the SIZE command in binary mode, or -1 if an exception was raised
    DLLLOCAL int64 sizeAsyncBlocking(const char* remotepath, ExceptionSink* xsink) {
        // the size is the number of octets that a binary mode transfer delivers (RFC 3659 section 4)
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "TYPE", "I", xsink));
        if (*xsink || (code / 100) != 2) {
            if (!*xsink) {
                xsink->raiseException("FTP-ERROR", "TYPE I failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }
        resp = sendMsgAsyncBlocking(code, "SIZE", remotepath, xsink);
        if (*xsink) {
            return -1;
        }
        // the reply is "213 <size>" (RFC 3659); any 2xx code is accepted, as by other SIZE callers; the response
        // includes the code, and the size is on the final line
        const char* p = resp ? resp->c_str() : "";
        if (const char* nl = strrchr(p, '\n')) {
            p = nl + 1;
        }
        if (strlen(p) >= 4 && qore_isdigit(p[0]) && qore_isdigit(p[1]) && qore_isdigit(p[2]) && p[3] == ' ') {
            p += 4;
        }
        while (*p == ' ') {
            ++p;
        }
        char* end = nullptr;
        errno = 0;
        long long size = ((code / 100) == 2 && qore_isdigit(*p)) ? strtoll(p, &end, 10) : -1;
        if (size < 0 || errno || (end && *end && !qore_isspace(*end))) {
            xsink->raiseException("FTP-SIZE-ERROR", "cannot get the size of '%s': %s",
                qore_msg_text(remotepath).c_str(), qore_ftp_reply_text(*resp).c_str());
            return -1;
        }
        return size;
    }

    DLLLOCAL int getAsyncBlocking(const char* remotepath, OutputStream* output_stream, ExceptionSink* xsink,
            int64 offset = 0) {
        // a stream that can only be written in this thread receives the data through a relay
        ReferenceHolder<FtpRelayOutputStream> relay(xsink);
        OutputStream* relay_target = nullptr;
        if (!output_stream->isIoThreadSafe()) {
            relay = new FtpRelayOutputStream;
            relay_target = output_stream;
            output_stream = *relay;
        }

        // 1. TYPE I (binary mode)
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "TYPE", "I", xsink));
        if (*xsink || (code / 100) != 2) {
            if (!*xsink) {
                xsink->raiseException("FTP-ERROR", "TYPE I failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        FtpStreamThreadAssignmentGuard stream_guard(output_stream, xsink);

        // PORT mode: use dedicated PORT transfer flow
        if (mode == FTP_MODE_PORT) {
            if (stream_guard.unassign()) {
                return -1;
            }
            int rc = portTransferAsyncBlocking("RETR", remotepath, nullptr, 0, nullptr, output_stream, nullptr,
                xsink, offset, *relay, relay_target);
            return !rc && !*xsink ? stream_guard.reassign() : -1;
        }

        // 2. Negotiate data channel (EPSV/PASV)
        std::string dhost;
        int dport;
        if (negotiateDataChannelAsync(dhost, dport, xsink)) {
            return -1;
        }

        // the restart offset is sent before the data connection is made, so nothing needs to be cleaned up if the
        // server rejects it; no other command is sent before RETR
        if (offset > 0 && sendRestartAsyncBlocking(offset, xsink)) {
            return -1;
        }

        if (stream_guard.unassign()) {
            return -1;
        }

        // 3. Create and submit data receive op (non-blocking — starts connecting)
        QoreObject* data_op_obj = nullptr;
        QoreObject* data_queue_obj = nullptr;
        FtpDataPollOperationPriv* data_op = createAndSubmitDataOp(
            dhost.c_str(), dport, true, nullptr, nullptr, output_stream, data_op_obj, data_queue_obj, xsink);
        if (!data_op) {
            return -1;
        }
        ReferenceHolder<QoreObject> data_op_holder(data_op_obj, xsink);
        FtpDataStatsGuard data_stats_guard(this, data_op);
        ReferenceHolder<QoreObject> data_queue_holder(data_queue_obj, xsink);
        if (relay && relay->setQueue(data_queue_obj, xsink)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            return -1;
        }

        // 4. RETR command on control channel
        resp = sendMsgAsyncBlocking(code, "RETR", remotepath, xsink);
        if (*xsink || (code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-GET-ERROR",
                    "RETR failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        // 5. Wait for data transfer to complete
        if (relay
            ? qore_ftp_wait_controller_queue_relay(*data_queue_holder, relay_target, stream_call, "FTP data transfer",
                xsink,
                data_op->getDataSocket(), "recv", data_stats_guard.start_us)
            : qore_ftp_wait_controller_queue(*data_queue_holder, "FTP data transfer", xsink,
                data_op->getDataSocket(), "recv", data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            // the reply to the transfer command is still pending, so the control connection cannot be used
            // further; the next operation makes a new connection
            disconnectIntern();
            return -1;
        }

        // 6. Read 226 completion response
        resp = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return -1;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-GET-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*resp).c_str());
            return -1;
        }

        return stream_guard.reassign();
    }

    //! Async PUT: upload data via async I/O controller
    DLLLOCAL int putAsyncBlocking(const void* data_ptr, size_t data_len,
            const char* remotename, ExceptionSink* xsink) {
        // 1. TYPE I
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "TYPE", "I", xsink));
        if (*xsink || (code / 100) != 2) {
            if (!*xsink) {
                xsink->raiseException("FTP-ERROR", "TYPE I failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        // PORT mode
        if (mode == FTP_MODE_PORT) {
            return portTransferAsyncBlocking("STOR", remotename,
                data_ptr, data_len, nullptr, nullptr, nullptr, xsink);
        }

        // 2. Negotiate data channel
        std::string dhost;
        int dport;
        if (negotiateDataChannelAsync(dhost, dport, xsink)) {
            return -1;
        }

        // 3. Create send data binary
        SimpleRefHolder<BinaryNode> send_bin(new BinaryNode);
        if (data_len) {
            send_bin->append(data_ptr, data_len);
        }

        // 4. Create and submit data send op
        QoreObject* data_op_obj = nullptr;
        QoreObject* data_queue_obj = nullptr;
        FtpDataPollOperationPriv* data_op = createAndSubmitDataOp(
            dhost.c_str(), dport, false, send_bin.release(), nullptr, nullptr, data_op_obj, data_queue_obj, xsink);
        if (!data_op) {
            return -1;
        }
        ReferenceHolder<QoreObject> data_op_holder(data_op_obj, xsink);
        FtpDataStatsGuard data_stats_guard(this, data_op);
        ReferenceHolder<QoreObject> data_queue_holder(data_queue_obj, xsink);

        // 5. STOR command
        resp = sendMsgAsyncBlocking(code, "STOR", remotename, xsink);
        if (*xsink || (code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-PUT-ERROR",
                    "STOR failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        // 6. Wait for data transfer
        if (qore_ftp_wait_controller_queue(*data_queue_holder, "FTP data transfer", xsink,
                data_op->getDataSocket(), "send", data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            // the reply to the transfer command is still pending, so the control connection cannot be used
            // further; the next operation makes a new connection
            disconnectIntern();
            return -1;
        }

        // 7. Read 226
        resp = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return -1;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-PUT-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*resp).c_str());
            return -1;
        }
        return 0;
    }

    //! Async PUT: upload an InputStream via async I/O controller
    DLLLOCAL int putAsyncBlocking(InputStream* input_stream, const char* remotename, ExceptionSink* xsink) {
        if (!input_stream->isIoThreadSafe()) {
            xsink->raiseException("FTP-PUT-ERROR", "InputStream is not I/O thread safe");
            return -1;
        }

        // 1. TYPE I
        int code;
        QoreStringNodeHolder resp(sendMsgAsyncBlocking(code, "TYPE", "I", xsink));
        if (*xsink || (code / 100) != 2) {
            if (!*xsink) {
                xsink->raiseException("FTP-ERROR", "TYPE I failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        FtpStreamThreadAssignmentGuard stream_guard(input_stream, xsink);

        // PORT mode
        if (mode == FTP_MODE_PORT) {
            if (stream_guard.unassign()) {
                return -1;
            }
            int rc = portTransferAsyncBlocking("STOR", remotename, nullptr, 0, input_stream, nullptr, nullptr,
                xsink);
            return !rc && !*xsink ? stream_guard.reassign() : -1;
        }

        // 2. Negotiate data channel
        std::string dhost;
        int dport;
        if (negotiateDataChannelAsync(dhost, dport, xsink)) {
            return -1;
        }

        if (stream_guard.unassign()) {
            return -1;
        }

        // 3. Create and submit data send op
        QoreObject* data_op_obj = nullptr;
        QoreObject* data_queue_obj = nullptr;
        FtpDataPollOperationPriv* data_op = createAndSubmitDataOp(
            dhost.c_str(), dport, false, nullptr, input_stream, nullptr, data_op_obj, data_queue_obj, xsink);
        if (!data_op) {
            return -1;
        }
        ReferenceHolder<QoreObject> data_op_holder(data_op_obj, xsink);
        FtpDataStatsGuard data_stats_guard(this, data_op);
        ReferenceHolder<QoreObject> data_queue_holder(data_queue_obj, xsink);

        // 4. STOR command
        resp = sendMsgAsyncBlocking(code, "STOR", remotename, xsink);
        if (*xsink || (code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            if (!*xsink) {
                xsink->raiseException("FTP-PUT-ERROR",
                    "STOR failed: %s", qore_ftp_reply_text(*resp).c_str());
            }
            return -1;
        }

        // 5. Wait for data transfer
        if (qore_ftp_wait_controller_queue(*data_queue_holder, "FTP data transfer", xsink,
                data_op->getDataSocket(), "send", data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            // the reply to the transfer command is still pending, so the control connection cannot be used
            // further; the next operation makes a new connection
            disconnectIntern();
            return -1;
        }

        // 6. Read 226
        resp = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return -1;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-PUT-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*resp).c_str());
            return -1;
        }

        return stream_guard.reassign();
    }

    //! Async LIST: directory listing via async I/O controller
    DLLLOCAL QoreStringNode* listAsyncBlocking(const char* path, const char* cmd,
            ExceptionSink* xsink) {
        // MLSD sets its transfer representation for this command only (RFC 3659 section 7.2).
        bool machine_listing = !strcmp(cmd, "MLSD");
        int code;
        QoreStringNodeHolder resp;
        if (!machine_listing) {
            resp = sendMsgAsyncBlocking(code, "TYPE", "A", xsink);
            if (*xsink || (code / 100) != 2) {
                if (!*xsink) {
                    xsink->raiseException("FTP-ERROR", "TYPE A failed: %s", qore_ftp_reply_text(*resp).c_str());
                }
                return nullptr;
            }
        }

        // PORT mode
        if (mode == FTP_MODE_PORT) {
            BinaryNode* output = nullptr;
            if (portTransferAsyncBlocking(cmd, (path && *path) ? path : nullptr,
                    nullptr, 0, nullptr, nullptr, &output, xsink)) {
                return nullptr;
            }
            if (output) {
                SimpleRefHolder<BinaryNode> holder(output);
                return new QoreStringNode(static_cast<const char*>(output->getPtr()),
                    output->size(), QCS_DEFAULT);
            }
            return new QoreStringNode("");
        }

        // 2. Negotiate data channel
        std::string dhost;
        int dport;
        if (negotiateDataChannelAsync(dhost, dport, xsink)) {
            return nullptr;
        }

        // 3. Create data receive op
        QoreObject* data_op_obj = nullptr;
        QoreObject* data_queue_obj = nullptr;
        FtpDataPollOperationPriv* data_op = createAndSubmitDataOp(
            dhost.c_str(), dport, true, nullptr, nullptr, nullptr, data_op_obj, data_queue_obj, xsink);
        if (!data_op) {
            return nullptr;
        }
        ReferenceHolder<QoreObject> data_op_holder(data_op_obj, xsink);
        FtpDataStatsGuard data_stats_guard(this, data_op);
        ReferenceHolder<QoreObject> data_queue_holder(data_queue_obj, xsink);

        // 4. Send the listing command
        resp = sendMsgAsyncBlocking(code, cmd,
            (path && *path) ? path : nullptr, xsink);
        if (*xsink) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            return nullptr;
        }
        // LIST and NLST historically return nothing on a 5xx reply.
        if ((code / 100) == 5 && !machine_listing) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            return nullptr;
        }
        if ((code / 100) != 1) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            xsink->raiseException("FTP-LIST-ERROR",
                "%s failed: %s", cmd, qore_ftp_reply_text(*resp).c_str());
            return nullptr;
        }

        // 5. Wait for data transfer
        if (qore_ftp_wait_controller_queue(*data_queue_holder, "FTP data transfer", xsink,
                data_op->getDataSocket(), "recv", data_stats_guard.start_us)) {
            qore_ftp_cancel_and_close_controller_socket(data_op->getDataSocket());
            // the reply to the transfer command is still pending, so the control connection cannot be used
            // further; the next operation makes a new connection
            disconnectIntern();
            return nullptr;
        }

        // 6. Get data
        ValueHolder result(data_op->getOutput(), xsink);

        // 7. Read 226
        resp = recvResponseAsyncBlocking(code, xsink);
        if (*xsink) {
            return nullptr;
        }
        if ((code / 100) != 2) {
            xsink->raiseException("FTP-LIST-ERROR",
                "transfer completion failed: %s", qore_ftp_reply_text(*resp).c_str());
            return nullptr;
        }

        // Convert binary to string
        if (result->getType() == NT_BINARY) {
            const BinaryNode* bin = result->get<const BinaryNode>();
            return new QoreStringNode(static_cast<const char*>(bin->getPtr()), bin->size(),
                QCS_DEFAULT);
        }
        return new QoreStringNode("");
    }

    DLLLOCAL int connectUnlocked(ExceptionSink* xsink) {
        return connectAsyncBlocking(xsink);
    }

    DLLLOCAL void disconnect() {
        if (m.trylock()) {
            ExceptionSink xsink;
            cancelAsync(&xsink);
            if (xsink) {
                xsink.clear();
            }
            m.lock();
        }
        disconnectIntern();
        m.unlock();
    }

    DLLLOCAL void clearWarningQueue(ExceptionSink* xsink) {
        Locker al(*this);
        clearStoredWarningQueue(xsink);
        control.clearWarningQueue(xsink);
        data.clearWarningQueue(xsink);
        applyWarningQueue(getAsyncControlSocketUnlocked(), xsink);
    }

    DLLLOCAL void setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq, QoreValue arg, int64 min_ms) {
        Locker al(*this);
        ReferenceHolder<Queue> qholder(wq, xsink);
        ValueHolder holder(arg, xsink);
        if (warning_ms <= 0 && warning_bs <= 0) {
            xsink->raiseException("SOCKET-SETWARNINGQUEUE-ERROR", "FtpClient::setWarningQueue() at least one of "
                "warning ms argument: " QLLD " and warning B/s argument: " QLLD " must be greater than zero; to "
                "clear, call FtpClient::clearWarningQueue() with no arguments", warning_ms, warning_bs);
            return;
        }
        if (warning_ms < 0) {
            warning_ms = 0;
        }
        if (warning_bs < 0) {
            warning_bs = 0;
        }

        clearStoredWarningQueue(xsink);
        {
            AutoLocker vl(values_m);
            warning_queue = qholder.release();
            warning_arg = holder.release();
        }
        this->warning_ms = warning_ms;
        this->warning_bs = warning_bs;
        warning_min_ms = min_ms;

        if (warning_queue) {
            warning_queue->ref();
        }
        control.setWarningQueue(xsink, warning_ms, warning_bs, warning_queue, warning_arg.refSelf(), min_ms);
        if (!*xsink) {
            if (warning_queue) {
                warning_queue->ref();
            }
            data.setWarningQueue(xsink, warning_ms, warning_bs, warning_queue, warning_arg.refSelf(), min_ms);
        }
        if (!*xsink) {
            applyWarningQueue(getAsyncControlSocketUnlocked(), xsink);
        }
    }

    DLLLOCAL QoreHashNode* getUsageInfo() const {
        Locker al(*this);
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        qore_socket_private::getUsageInfo(control, **h, data);
        int64 bs = h->getKeyValue("bytes_sent").getAsBigInt() + acc_bytes_sent.load(std::memory_order_relaxed);
        int64 br = h->getKeyValue("bytes_recv").getAsBigInt() + acc_bytes_recv.load(std::memory_order_relaxed);
        int64 us = h->getKeyValue("us_sent").getAsBigInt() + acc_us_sent.load(std::memory_order_relaxed);
        int64 ur = h->getKeyValue("us_recv").getAsBigInt() + acc_us_recv.load(std::memory_order_relaxed);
        if (QoreSocketObject* async_ctrl = getAsyncControlSocketUnlocked()) {
            my_socket_priv* sp = my_socket_priv::getPriv(*async_ctrl);
            if (sp && sp->socket) {
                int64 cbs = 0, cbr = 0, cus = 0, cur = 0;
                qore_socket_private::get(*sp->socket)->readTransferStats(cbs, cbr, cus, cur);
                bs += cbs;
                br += cbr;
                us += cus;
                ur += cur;
            }
        }
        h->setKeyValue("bytes_sent", bs, nullptr);
        h->setKeyValue("bytes_recv", br, nullptr);
        h->setKeyValue("us_sent", us, nullptr);
        h->setKeyValue("us_recv", ur, nullptr);
        return h.release();
    }

    DLLLOCAL void clearStats() {
        Locker al(*this);
        control.clearStats();
        data.clearStats();
        acc_bytes_sent.store(0, std::memory_order_relaxed);
        acc_bytes_recv.store(0, std::memory_order_relaxed);
        acc_us_sent.store(0, std::memory_order_relaxed);
        acc_us_recv.store(0, std::memory_order_relaxed);
        if (QoreSocketObject* async_ctrl = getAsyncControlSocketUnlocked()) {
            async_ctrl->clearStats();
        }
    }

    DLLLOCAL static qore_ftp_private* get(QoreFtpClient& ftp) {
        return ftp.priv;
    }

    DLLLOCAL static qore_ftp_private* get(const QoreFtpClient& ftp) {
        return ftp.priv;
    }
};

// Copy under the setter's lock so a concurrent replacement cannot free the source during the copy.
QoreStringNode* QoreFtpClientClass::copyUrlPath() const {
    auto* p = qore_ftp_private::get(*this);
    AutoLocker al(p->url_lock);
    return p->url_path ? new QoreStringNode(p->url_path) : nullptr;
}

QoreStringNode* QoreFtpClientClass::copyUserName() const {
    auto* p = qore_ftp_private::get(*this);
    AutoLocker al(p->url_lock);
    return p->user ? new QoreStringNode(p->user) : nullptr;
}

QoreStringNode* QoreFtpClientClass::copyPassword() const {
    auto* p = qore_ftp_private::get(*this);
    AutoLocker al(p->url_lock);
    return p->pass ? new QoreStringNode(p->pass) : nullptr;
}

QoreStringNode* QoreFtpClientClass::copyHostName() const {
    auto* p = qore_ftp_private::get(*this);
    AutoLocker al(p->url_lock);
    return p->host ? new QoreStringNode(p->host) : nullptr;
}

QoreFtpClient::QoreFtpClient(const QoreString* url, ExceptionSink* xsink) : priv(new qore_ftp_private(url, xsink)) {
}

QoreFtpClient::QoreFtpClient() : priv(new qore_ftp_private) {
}

QoreFtpClient::~QoreFtpClient() {
   priv->disconnectIntern();
   delete priv;
}

static inline int getFTPCode(QoreString* str) {
   if (str->strlen() < 3)
      return -1;
   const char* b = str->c_str();
   return (b[0] - 48) * 100 + (b[1] - 48) * 10 + (b[0] - 48);
}

// public locked
int QoreFtpClient::disconnect() {
   // a transfer uses the connection if it calls this thread's code
   if (priv->stream_call.inCall()) {
      return -1;
   }
   priv->disconnect();
   return 0;
}

// public locked
int QoreFtpClient::connect(ExceptionSink* xsink) {
   return priv->connect(xsink);
}

// public locked
QoreHashNode* QoreFtpClient::sendControlMessage(const char* cmd, const char* arg, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }

    int code;
    QoreStringNodeHolder mr(priv->sendMsg(code, cmd, arg, xsink));
    if (!mr) {
        assert(*xsink);
        return nullptr;
    }

    // remove code string from message
    assert(mr->find(' ') == 3);
    mr->splice(0, 4, xsink);
    assert(!*xsink);

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclFtpResponseInfo, xsink), xsink);
    rv->setKeyValue("code", code, xsink);
    rv->setKeyValue("msg", mr.release(), xsink);
    return rv.release();
}

// public locked
QoreStringNode* QoreFtpClient::list(const char* path, bool long_list, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return nullptr;

    QoreStringNode* rv = priv->listAsyncBlocking(path, long_list ? "LIST" : "NLST", xsink);
    sl.unlock();
    return rv;
}

// Take one FTP reply or listing line. A pathname may contain spaces, including leading and trailing ones.
static std::string_view ftp_take_line(std::string_view& text) {
    size_t end = text.find('\n');
    auto line = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

QoreHashNode* QoreFtpClient::getFeatures(ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }
    int code;
    QoreStringNodeHolder response(priv->sendMsg(code, "FEAT", nullptr, xsink));
    if (*xsink) {
        return nullptr;
    }
    sl.unlock();
    ReferenceHolder<QoreHashNode> features(new QoreHashNode(stringTypeInfo), xsink);
    if (code == 500 || code == 502) {
        return features.release();
    }
    if (code != 211) {
        xsink->raiseException("FTP-FEAT-ERROR", "FEAT failed: %s", qore_ftp_reply_text(*response).c_str());
        return nullptr;
    }
    std::string_view text(response->c_str(), response->size());
    while (!text.empty()) {
        auto line = ftp_take_line(text);
        if (line.empty() || line.front() != ' ') {
            continue;
        }
        line.remove_prefix(1);
        size_t sep = line.find(' ');
        std::string key(line.substr(0, sep));
        if (key.empty() || key.find('\0') != key.npos) {
            xsink->raiseException("FTP-FEAT-ERROR", "invalid feature name in FEAT reply");
            return nullptr;
        }
        for (char& c : key) {
            if (c >= 'a' && c <= 'z') {
                c -= 'a' - 'A';
            }
        }
        auto params = sep == line.npos ? line.substr(line.size()) : line.substr(sep + 1);
        features->setKeyValue(key.c_str(), new QoreStringNode(params.data(), params.size()), xsink);
    }
    return features.release();
}

static QoreListNode* ftp_parse_entries(const QoreString* response, bool control_reply, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> entries(new QoreListNode(hashdeclFtpEntryInfo->getTypeInfo()), xsink);
    std::string_view text(response->c_str(), response->size());
    while (!text.empty()) {
        auto line = ftp_take_line(text);
        if (control_reply) {
            // Intermediate lines of a 250 MLST reply have an additional space before the entry.
            if (line.empty() || line.front() != ' ') {
                continue;
            }
            line.remove_prefix(1);
        }
        size_t sep = line.find(' ');
        if (sep == line.npos || sep + 1 == line.size() || line.find('\0') != line.npos) {
            xsink->raiseException("FTP-FACTS-ERROR", "expected FTP facts, a space, and a pathname");
            return nullptr;
        }
        auto fields = line.substr(0, sep);
        auto path = line.substr(sep + 1);
        ReferenceHolder<QoreHashNode> facts(new QoreHashNode(stringTypeInfo), xsink);
        while (!fields.empty()) {
            size_t end = fields.find(';');
            auto field = fields.substr(0, end);
            size_t eq = field.find('=');
            if (end == fields.npos || eq == field.npos || !eq) {
                xsink->raiseException("FTP-FACTS-ERROR", "expected a name=value; fact in the FTP listing");
                return nullptr;
            }
            std::string key(field.substr(0, eq));
            for (char& c : key) {
                if (c >= 'A' && c <= 'Z') {
                    c += 'a' - 'A';
                }
            }
            if (facts->existsKey(key.c_str())) {
                xsink->raiseException("FTP-FACTS-ERROR", "duplicate FTP fact '%s'",
                    qore_msg_text(key.c_str()).c_str());
                return nullptr;
            }
            auto value = field.substr(eq + 1);
            facts->setKeyValue(key.c_str(), new QoreStringNode(value.data(), value.size()), xsink);
            fields.remove_prefix(end + 1);
        }
        ReferenceHolder<QoreHashNode> entry(new QoreHashNode(hashdeclFtpEntryInfo, xsink), xsink);
        entry->setKeyValue("name", new QoreStringNode(path.data(), path.size()), xsink);
        entry->setKeyValue("facts", facts.release(), xsink);
        entries->push(entry.release(), xsink);
    }
    if (control_reply && !entries->size()) {
        xsink->raiseException("FTP-FACTS-ERROR", "MLST reply contains no entry");
        return nullptr;
    }
    return entries.release();
}

QoreListNode* QoreFtpClient::mlst(const char* path, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }
    int code;
    QoreStringNodeHolder response(priv->sendMsg(code, "MLST", path, xsink));
    if (*xsink) {
        return nullptr;
    }
    sl.unlock();
    if (code != 250) {
        xsink->raiseException("FTP-MLST-ERROR", "MLST failed: %s", qore_ftp_reply_text(*response).c_str());
        return nullptr;
    }
    return ftp_parse_entries(*response, true, xsink);
}

QoreListNode* QoreFtpClient::mlsd(const char* path, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }
    QoreStringNodeHolder listing(priv->listAsyncBlocking(path, "MLSD", xsink));
    sl.unlock();
    return listing ? ftp_parse_entries(*listing, false, xsink) : nullptr;
}

// public locked
int QoreFtpClient::put(const char* localpath, const char* remotename, ExceptionSink* xsink) {
    printd(5, "QoreFtpClient::put(%s, %s)\n", localpath, remotename ? remotename : "NULL");

    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(localpath, QSEC_READ, xsink)) {
        return -1;
    }

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    TmpLocalName ln(remotename, localpath);
    SimpleRefHolder<QoreStringNode> path(new QoreStringNode(localpath));
    ExceptionSink open_xsink;
    SimpleRefHolder<FileInputStream> is(new FileInputStream(*path, -1, 0, &open_xsink));
    if (open_xsink) {
        qore_ftp_raise_file_open_error(open_xsink, localpath, xsink);
        return -1;
    }

    int rv = priv->putAsyncBlocking(*is, *ln, xsink);
    sl.unlock();
    return rv;
}

// public locked
int QoreFtpClient::put(InputStream *is, const char* remotename, ExceptionSink* xsink) {
    printd(5, "QoreFtpClient::put(InputStream, %s)\n", remotename ? remotename : "NULL");

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    int rv = priv->putAsyncBlocking(is, remotename, xsink);
    sl.unlock();
    return rv;
}

// public locked
int QoreFtpClient::putData(const void *data, size_t len, const char* remotename, ExceptionSink* xsink) {
   assert(remotename);

   printd(5, "QoreFtpClient::putData(%p, %ld, %s)\n", data, len, remotename);

   qore_ftp_private::Locker sl(*priv);
   if (priv->checkConnectedUnlocked(xsink))
      return -1;

   int rv = priv->putAsyncBlocking(data, len, remotename, xsink);
   sl.unlock();
   return rv;
}

// public locked
int QoreFtpClient::get(const char* remotepath, const char* localname, ExceptionSink* xsink) {
    printd(5, "QoreFtpClient::get(%s, %s)\n", remotepath, localname ? localname : "NULL");

    TmpLocalName ln(localname, remotepath);
    FtpLocalTempPath tmp_path(*ln);
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh) {
        if (!smh->checkFilesystemAccess(*ln, QSEC_WRITE | QSEC_CREATE, xsink)
                || !smh->checkFilesystemAccess(tmp_path.c_str(),
                    QSEC_READ | QSEC_WRITE | QSEC_CREATE | QSEC_DELETE, xsink)) {
            return -1;
        }
    }

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return -1;
    }

    SimpleRefHolder<QoreStringNode> path(new QoreStringNode(tmp_path.c_str()));
    ExceptionSink open_xsink;
    SimpleRefHolder<FileOutputStream> os(new FileOutputStream(*path, O_WRONLY | O_CREAT | O_EXCL, 0644,
        QCS_DEFAULT, &open_xsink));
    if (open_xsink) {
        qore_ftp_raise_file_open_error(open_xsink, tmp_path.c_str(), xsink);
        return -1;
    }
    tmp_path.activate();

    int rv = priv->getAsyncBlocking(remotepath, *os, xsink);
    sl.unlock();
    if (rv) {
        if (!os->isClosed()) {
            ExceptionSink close_xsink;
            os->close(&close_xsink);
            if (close_xsink) {
                close_xsink.clear();
            }
        }
        return rv;
    }
    // the identity of the file written, which the copy must read (qore#7498)
    struct stat tmp_sbuf;
    if (fstat(os->getFD(), &tmp_sbuf)) {
        xsink->raiseErrnoException("FTP-FILE-WRITE-ERROR", errno, "cannot get the status of temporary file '%s'",
            qore_msg_path(tmp_path.c_str()).c_str());
        return -1;
    }
    os->close(xsink);
    os.discard();
    if (*xsink) {
        return -1;
    }

    return qore_ftp_write_temp_file_to_local_path(tmp_path.c_str(), tmp_sbuf.st_dev, tmp_sbuf.st_ino, *ln, xsink);
}

// public locked
int QoreFtpClient::get(const char* remotepath, OutputStream *os, ExceptionSink* xsink) {
   printd(5, "QoreFtpClient::get(%s, OutputStream)\n", remotepath);

   qore_ftp_private::Locker sl(*priv);
   if (priv->checkConnectedUnlocked(xsink))
      return -1;

   int rv = priv->getAsyncBlocking(remotepath, os, xsink);
   sl.unlock();
   return rv;
}

// public locked
int QoreFtpClient::get(const char* remotepath, OutputStream* os, int64 offset, ExceptionSink* xsink) {
    if (offset < 0) {
        xsink->raiseException("FTP-GET-ERROR", "the restart offset cannot be negative; got: %lld", (long long)offset);
        return -1;
    }

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return -1;
    }

    int rv = priv->getAsyncBlocking(remotepath, os, xsink, offset);
    sl.unlock();
    return rv;
}

// public locked
int64 QoreFtpClient::size(const char* remotepath, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return -1;
    }

    return priv->sizeAsyncBlocking(remotepath, xsink);
}

// public locked
QoreStringNode* QoreFtpClient::getAsString(const char* remotepath, ExceptionSink* xsink) {
    return getAsString(xsink, remotepath, QCS_DEFAULT);
}

QoreStringNode* QoreFtpClient::getAsString(ExceptionSink* xsink, const char* remotepath,
        const QoreEncoding* encoding) {
    printd(5, "QoreFtpClient::getAsString(%s)\n", remotepath);

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }

    SimpleRefHolder<BinaryNode> data(priv->getAsyncBlocking(remotepath, xsink));
    sl.unlock();
    if (*xsink || !*data) {
        return nullptr;
    }
    return new QoreStringNode(static_cast<const char*>((*data)->getPtr()),
        (*data)->size(), encoding);
}

// public locked
BinaryNode* QoreFtpClient::getAsBinary(const char* remotepath, ExceptionSink* xsink) {
    printd(5, "QoreFtpClient::getAsBinary(%s)\n", remotepath);

    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink)) {
        return nullptr;
    }

    BinaryNode* rv = priv->getAsyncBlocking(remotepath, xsink);
    sl.unlock();
    return rv;
}

// public locked
int QoreFtpClient::rename(const char* from, const char* to, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    printd(FTPDEBUG, "QoreFtpClient::rename(from=%s, to=%s)\n", from, to);

    int code;
    FtpResp resp(priv->sendMsg(code, "RNFR", from, xsink));
    if (*xsink)
        return -1;

    if ((code / 100) != 3) {
        xsink->raiseException("FTP-RENAME-ERROR", "rename('%s' -> '%s'): server rejected original path: FTP server "
            "replied: %s", qore_msg_text(from).c_str(), qore_msg_text(to).c_str(),
            qore_ftp_reply_text(resp.getStr()).c_str());
        return -1;
    }

    resp.assign(priv->sendMsg(code, "RNTO", to, xsink));
    if (*xsink)
        return -1;

    if ((code / 100) != 2) {
        xsink->raiseException("FTP-RENAME-ERROR", "rename('%s' -> '%s'): server rejected target path: FTP server "
            "replied: %s", qore_msg_text(from).c_str(), qore_msg_text(to).c_str(),
            qore_ftp_reply_text(resp.getStr()).c_str());
        return -1;
    }

    return 0;
}

// public locked
int QoreFtpClient::cwd(const char* dir, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    int code;
    QoreStringNode* mr = priv->sendMsg(code, "CWD", dir, xsink);
    if (!mr) {
        assert(*xsink);
        return -1;
    }

    sl.unlock();

    QoreStringNodeHolder p(mr);
    if ((code / 100) == 2)
        return 0;

    p->chomp();
    xsink->raiseException("FTP-CWD-ERROR", "FTP server returned an error to the CWD command: %s",
        qore_ftp_reply_text(*p).c_str());
    return -1;
}

static QoreStringNode* get_ftp_quoted_string(QoreStringNode* str) {
    // find leading quote
    qore_offset_t start = str->find('"');
    if (start >= 0) {
        ++start;
        qore_offset_t end = str->rfind('"');
        if (end > start) {
            int et = str->size() - end;
            str->replace(0, start, (const char*)0);
            str->replace(str->size() - et, et, (const char*)0);
            str->replaceAll("\"\"", "\"");
        }
    }

    return str;
}

// public locked
QoreStringNode* QoreFtpClient::pwd(ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return nullptr;

    int code;
    QoreStringNode* mr = priv->sendMsg(code, "PWD", 0, xsink);
    if (!mr) {
        assert(*xsink);
        return nullptr;
    }

    sl.unlock();

    QoreStringNodeHolder p(mr);
    if ((getFTPCode(*p) / 100) == 2) {
        QoreStringNode* rv = p->substr(4, xsink);
        assert(!*xsink); // not possible to have an exception here
        rv->chomp();
        return get_ftp_quoted_string(rv);
    }
    p->chomp();
    xsink->raiseException("FTP-PWD-ERROR", "FTP server returned an error response to the PWD command: %s",
        qore_ftp_reply_text(*p).c_str());
    return nullptr;
}

// public locked
int QoreFtpClient::del(const char* file, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    int code;
    QoreStringNode* mr = priv->sendMsg(code, "DELE", file, xsink);
    if (!mr) {
        assert(*xsink);
        return -1;
    }

    sl.unlock();

    QoreStringNodeHolder p(mr);
    if ((code / 100) == 2)
        return 0;

    p->chomp();
    xsink->raiseException("FTP-DELETE-ERROR", "FTP server returned an error to the DELE command: %s",
        qore_ftp_reply_text(*p).c_str());
    return -1;
}

int QoreFtpClient::mkdir(const char* remotepath, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    int code;
    QoreStringNode* mr = priv->sendMsg(code, "MKD", remotepath, xsink);
    if (!mr) {
        assert(*xsink);
        return -1;
    }

    sl.unlock();

    QoreStringNodeHolder p(mr);
    if ((code / 100) == 2)
        return 0;

    p->chomp();
    xsink->raiseException("FTP-MKDIR-ERROR", "FTP server returned an error to the MKD command: %s",
        qore_ftp_reply_text(*p).c_str());
    return -1;
}

int QoreFtpClient::rmdir(const char* remotepath, ExceptionSink* xsink) {
    qore_ftp_private::Locker sl(*priv);
    if (priv->checkConnectedUnlocked(xsink))
        return -1;

    int code;
    QoreStringNode* mr = priv->sendMsg(code, "RMD", remotepath, xsink);
    if (!mr) {
        assert(*xsink);
        return -1;
    }

    sl.unlock();

    QoreStringNodeHolder p(mr);
    if ((code / 100) == 2)
        return 0;

    p->chomp();
    xsink->raiseException("FTP-RMDIR-ERROR", "FTP server returned an error to the RMD command: %s",
        qore_ftp_reply_text(*p).c_str());
    return -1;
}

void QoreFtpClient::setURL(const QoreString* url, ExceptionSink* xsink) {
    qore_ftp_private::Locker al(*priv);
    priv->setURLIntern(url, xsink);
}

QoreStringNode* QoreFtpClient::getURL() const {
    qore_ftp_private::Locker al(*priv);
    QoreStringNode* url = new QoreStringNode("ftp");
    if (priv->secure)
        url->concat('s');
    url->concat("://");
    if (priv->user) {
        q_concat_url_userinfo(*url, priv->user, false);
        if (priv->pass) {
            url->concat(':');
            q_concat_url_userinfo(*url, priv->pass, true);
        }
        url->concat('@');
    }
    if (priv->host) {
        // an IPv6 address literal is given in brackets (RFC 3986 section 3.2.2; qore#8645), with its zone after the
        // RFC 6874 delimiter "%25", as the URL parser reads it, also for an IPv6 host in brackets, such as a
        // "socket=" host in brackets (qore#8789); the URL parser and FtpClient::setHostName() refuse an IPv6 address
        // with a zone that no URL can carry, but other hosts are written as given and not all of them are read back
        // from the URL (ex: the path of a "socket=" host or a host with a port); a host set with the C++ API
        // (setHostName()) is not checked, and the writer gives a URL that the parser refuses for an IPv6 address with
        // such a zone
        // a port that is set is written as before; without one, a host with a ':' (ex: one that the compatibility
        // reading took from user information) is followed by the default port, as it would otherwise be read back
        // as a host and a port (qore#9640)
        std::string host;
        q_url_append_host_port(host, priv->host, strlen(priv->host), priv->port,
            priv->port ? -1 : DEFAULT_FTP_CONTROL_PORT);
        url->concat(host.c_str(), host.size());
    } else if (priv->port) {
        url->sprintf(":%d", priv->port);
    }
    return url;
}

void QoreFtpClient::setPort(int p) {
    priv->port = p;
}

void QoreFtpClient::setUserName(const char* u) {
    qore_ftp_private::Locker al(*priv);
    AutoLocker fields(priv->url_lock);
    if (priv->user)
        free(priv->user);
    priv->user = u ? strdup(u) : 0;
}

void QoreFtpClient::setPassword(const char* p) {
    qore_ftp_private::Locker al(*priv);
    AutoLocker fields(priv->url_lock);
    if (priv->pass)
        free(priv->pass);
    priv->pass = p ? strdup(p) : 0;
}

void QoreFtpClient::setHostName(const char* h) {
    qore_ftp_private::Locker al(*priv);
    AutoLocker fields(priv->url_lock);
    if (priv->host)
        free(priv->host);
    priv->host = h ? strdup(h) : 0;
}

int QoreFtpClient::setSecure() {
    qore_ftp_private::Locker al(*priv);
    if (priv->control_connected)
        return -1;
    priv->secure = priv->secure_data = true;
    return 0;
}

int QoreFtpClient::setInsecure() {
    qore_ftp_private::Locker al(*priv);
    if (priv->control_connected)
        return -1;
    priv->secure = priv->secure_data = false;
    return 0;
}

int QoreFtpClient::setInsecureData() {
    qore_ftp_private::Locker al(*priv);
    if (priv->control_connected)
        return -1;
    priv->secure_data = false;
    return 0;
}

void QoreFtpClient::setSslVerifyMode(int mode) {
    assert(mode >= QORE_SSL_VERIFY_MODE_UNSET);
    priv->ssl_verify_mode.store(mode, std::memory_order_relaxed);
}

int QoreFtpClient::getSslVerifyMode() const {
    return priv->ssl_verify_mode.load(std::memory_order_relaxed);
}

int QoreFtpClient::setMaxResponseBodySize(int64 size, ExceptionSink* xsink) {
    if (size < 0) {
        xsink->raiseException("FTP-OPTION-ERROR", "the maximum response body size must not be negative (value passed: "
            QLLD ")", size);
        return -1;
    }
    priv->max_response_body_size.store(size, std::memory_order_relaxed);
    return 0;
}

int64 QoreFtpClient::getMaxResponseBodySize() const {
    return priv->getMaxResponseBodySize();
}

int QoreFtpClient::limitMaxResponseBodySize(int64 limit, ExceptionSink* xsink) {
    if (limit <= 0) {
        xsink->raiseException("FTP-OPTION-ERROR", "the limit of the maximum response body size must be positive "
            "(value passed: " QLLD ")", limit);
        return -1;
    }
    int64 current = priv->max_response_body_size_limit.load(std::memory_order_relaxed);
    while ((!current || limit < current)
        && !priv->max_response_body_size_limit.compare_exchange_weak(current, limit, std::memory_order_relaxed)) {
    }
    return 0;
}

int64 QoreFtpClient::getMaxResponseBodySizeLimit() const {
    return priv->max_response_body_size_limit.load(std::memory_order_relaxed);
}

// returns true if the control connection can only be established with a secure connection
bool QoreFtpClient::isSecure() const {
    return priv->secure;
}

// returns true if data connections can only be established with a secure connection
bool QoreFtpClient::isDataSecure() const {
    return priv->secure_data;
}

bool QoreFtpClient::isConnected() const {
    return priv->control_connected;
}

const char* QoreFtpClient::getSSLCipherName() const {
    return priv->getSSLCipherName();
}

const char* QoreFtpClient::getSSLCipherVersion() const {
    return priv->getSSLCipherVersion();
}

long QoreFtpClient::verifyPeerCertificate() const {
    return priv->verifyPeerCertificate();
}

long qore_ftp_client_ops::verifyPeerCertificateImpl(QoreFtpClient* b, ExceptionSink* xsink) {
    return b->priv->verifyPeerCertificate(xsink);
}

void QoreFtpClient::setModeAuto() {
    qore_ftp_private::Locker al(*priv);
    priv->mode = FTP_MODE_UNKNOWN;
    priv->manual_mode = false;
}

void QoreFtpClient::setModeEPSV() {
    qore_ftp_private::Locker al(*priv);
    priv->mode = FTP_MODE_EPSV;
    priv->manual_mode = true;
}

void QoreFtpClient::setModePASV() {
    qore_ftp_private::Locker al(*priv);
    priv->mode = FTP_MODE_PASV;
    priv->manual_mode = true;
}

void QoreFtpClient::setModePORT() {
    qore_ftp_private::Locker al(*priv);
    priv->mode = FTP_MODE_PORT;
    priv->manual_mode = true;
}

const char* QoreFtpClient::getMode() const {
    switch (priv->mode) {
        case FTP_MODE_PORT: return "port";
        case FTP_MODE_PASV: return "pasv";
        case FTP_MODE_EPSV: return "epsv";
    }
    return "auto";
}

int QoreFtpClient::getPort() const {
    return priv->port;
}

const char* QoreFtpClient::getUserName() const {
    return priv->user;
}

const char* QoreFtpClient::getPassword() const {
    return priv->pass;
}

const char* QoreFtpClient::getHostName() const {
    return priv->host;
}

void qore_ftp_client_ops::setEventQueueImpl(QoreFtpClient* b, ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    b->priv->setEventQueue(xsink, q, arg, with_data);
}

void qore_ftp_client_ops::setControlEventQueueImpl(QoreFtpClient* b, ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    b->priv->setControlEventQueue(xsink, q, arg, with_data);
}

void qore_ftp_client_ops::setDataEventQueueImpl(QoreFtpClient* b, ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    b->priv->setDataEventQueue(xsink, q, arg, with_data);
}

void qore_ftp_client_ops::setSslTrustStoreImpl(QoreFtpClient* b, QoreSSLTrustStore* ts) {
    if (ts) {
        ts->ref();
    }
    {
        AutoLocker al(b->priv->ssl_trust_lock);
        std::swap(ts, b->priv->ssl_trust_store);
    }
    // the old one is released outside the lock
    if (ts) {
        ts->deref();
    }
}

void qore_ftp_client_ops::cleanupImpl(QoreFtpClient* b, ExceptionSink* xsink) {
    b->priv->cleanup(xsink);
}

void QoreFtpClient::clearWarningQueue(ExceptionSink* xsink) {
    priv->clearWarningQueue(xsink);
}

void QoreFtpClient::setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq,
        QoreValue arg, int64 min_ms) {
    priv->setWarningQueue(xsink, warning_ms, warning_bs, wq, arg, min_ms);
}

QoreHashNode* QoreFtpClient::getUsageInfo() const {
    return priv->getUsageInfo();
}

void QoreFtpClient::clearStats() {
    priv->clearStats();
}

void qore_ftp_client_ops::setTimeoutImpl(QoreFtpClient* b, int timeout_ms) {
    b->priv->timeout_ms = timeout_ms;
}

int qore_ftp_client_ops::getTimeoutImpl(QoreFtpClient* b) {
    return b->priv->timeout_ms;
}

void QoreFtpClient::setNetworkFamily(int family) {
    priv->setNetworkFamily(family);
}

int QoreFtpClient::getNetworkFamily() const {
    return priv->getNetworkFamily();
}

QoreHashNode* QoreFtpClient::getControlPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
    return priv->getControlPeerInfo(xsink, host_lookup);
}

QoreHashNode* QoreFtpClient::getDataPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
    return priv->getDataPeerInfo(xsink, host_lookup);
}

QoreHashNode* QoreFtpClient::getControlSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
    return priv->getControlSocketInfo(xsink, host_lookup);
}

QoreHashNode* QoreFtpClient::getDataSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
    return priv->getDataSocketInfo(xsink, host_lookup);
}

QoreListNode* qore_ftp_client_check_values(AbstractPrivateData* pd) {
    QoreFtpClientClass* ftp = static_cast<QoreFtpClientClass*>(pd);
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    qore_ftp_private* priv = qore_ftp_private::get(*ftp);
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        auto append_list = [&](QoreListNode* src) -> bool {
            if (!src) {
                return false;
            }
            ReferenceHolder<QoreListNode> holder(src, &xs);
            ConstListIterator i(*holder);
            while (i.next()) {
                rv->push(i.getReferencedValue(), nullptr);
            }
            return true;
        };
        // the stored queues and arguments are only referenced under values_m, a leaf lock that is never held across
        // I/O or Qore code, and the queues are read after it, so that no value can be released with it held (an
        // exception unwinds the lock before the list); the client's main lock m is not taken, as it is held while get() writes to a Qore
        // OutputStream, which can call this visitor in the same thread (qore#6948)
        Queue* queues[3] = {};
        ON_BLOCK_EXIT([&queues, &xs] () {
            for (Queue* queue : queues) {
                if (queue) {
                    queue->deref(&xs);
                }
            }
        });
        {
            AutoLocker al(priv->values_m);
            for (const QoreValue* arg : {&priv->event_arg, &priv->data_event_arg, &priv->warning_arg}) {
                if (*arg) {
                    rv->push(arg->refSelf(), nullptr);
                }
            }
            unsigned n = 0;
            for (Queue* queue : {priv->event_queue, priv->data_event_queue, priv->warning_queue}) {
                if (queue) {
                    queue->ref();
                    queues[n++] = queue;
                }
            }
        }
        for (Queue* queue : queues) {
            if (queue && !append_list(qore_queue_check_values(queue))) {
                return nullptr;
            }
        }
        // the sockets are members of the private data, and each visitor takes only the socket's own leaf locks
        if (!append_list(qore_socket_private::get(priv->control)->getValuesForCheck())) {
            return nullptr;
        }
        if (!append_list(qore_socket_private::get(priv->data)->getValuesForCheck())) {
            return nullptr;
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}
