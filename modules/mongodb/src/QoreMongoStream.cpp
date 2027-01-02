/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMongoStream.cpp

    Qore mongodb module - Interruptible stream wrapper implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#include "QoreMongoStream.h"
#include "QoreMongoErrorMask.h"

#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <vector>

static bool qore_mongoc_verbose_enabled() {
    QoreEnvironmentValue env_holder("QORE_MONGODB_VERBOSE");
    const char* env = env_holder.c_str();
    if (!env || !*env) {
        return false;
    }
    char* end = nullptr;
    long level = strtol(env, &end, 10);
    if (end == env) {
        return false;
    }
    return level > 2;
}

static void qore_mongoc_log_handler(mongoc_log_level_t level, const char* domain, const char* message,
        void* user_data) {
    if ((level == MONGOC_LOG_LEVEL_DEBUG || level == MONGOC_LOG_LEVEL_TRACE) && !qore_mongoc_verbose_enabled()) {
        return;
    }
    // the driver's messages can contain the error texts of servers and so the credentials of a client: they are
    // masked with the credentials of every client (qoretechnologies/qore#8944)
    try {
        std::string masked = qore_mongo_mask_log_message(message);
        mongoc_log_default_handler(level, domain, masked.c_str(), user_data);
    } catch (std::exception&) {
        mongoc_log_default_handler(level, domain, "(message not shown: it could not be masked)", user_data);
    }
}

void qore_mongo_set_log_handler() {
    mongoc_log_set_handler(qore_mongoc_log_handler, nullptr);
}

// the driver's structured log (mongoc_structured_log_*, MONGODB_LOG_*) exists from libmongoc 1.30.0 on, in 1.x and in
// 2.x; an older driver has none, and all of its log messages go through the handler set above, which masks them
#if MONGOC_CHECK_VERSION(1, 30, 0)
namespace {
//! holds a BSON document of the driver and frees it (bson_t is aligned, so std::unique_ptr cannot hold it without
//! a warning)
class BsonHolder {
public:
    explicit BsonHolder(bson_t* doc) : doc(doc) {
    }

    ~BsonHolder() {
        if (doc) {
            bson_destroy(doc);
        }
    }

    BsonHolder(const BsonHolder&) = delete;
    BsonHolder& operator=(const BsonHolder&) = delete;

    bson_t* get() const {
        return doc;
    }

private:
    bson_t* doc;
};

//! frees a text of libbson
struct BsonFreeDeleter {
    void operator()(char* str) const {
        bson_free(str);
    }
};

//! frees structured log options
struct StructuredLogOptsDeleter {
    void operator()(mongoc_structured_log_opts_t* opts) const {
        mongoc_structured_log_opts_destroy(opts);
    }
};

//! returns the stream that libmongoc's default structured log handler would write to: \c MONGODB_LOG_PATH names it
//! ("stderr", the default, "stdout" or a file, which is appended to); never closed, as the driver can log at exit
FILE* qore_mongo_open_structured_log_stream() {
    QoreEnvironmentValue path_holder("MONGODB_LOG_PATH");
    const char* path = path_holder.c_str();
    if (!path || !*path || !strcmp(path, "stderr")) {
        return stderr;
    }
    if (!strcmp(path, "stdout")) {
        return stdout;
    }
    // not inherited by child processes; a named pipe without a reader fails (ENXIO): waiting for one would block every
    // thread that logs, as the stream is opened once for the process
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NONBLOCK, 0666);
    if (fd >= 0) {
        // only the open must not wait: an entry is written whole, as before
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
            int err = errno;
            close(fd);
            fd = -1;
            errno = err;
        }
    }
    FILE* stream = fd >= 0 ? fdopen(fd, "a") : nullptr;
    if (!stream) {
        if (fd >= 0) {
            close(fd);
        }
        fprintf(stderr, "Failed to open log file '%s' with error: '%s'. Logging to stderr instead.\n", path,
            strerror(errno));
        return stderr;
    }
    return stream;
}

FILE* qore_mongo_structured_log_stream() {
    // opened once, by the first entry
    static FILE* stream = qore_mongo_open_structured_log_stream();
    return stream;
}

//! begins an array element whose elements are appended with their own keys ("0", "1", ...), as they are copied from
//! another array (an array builder would give the keys itself); libbson 2.3.0 renamed bson_append_array_begin() to
//! bson_append_array_unsafe_begin() and deprecated the old name
bool qore_mongo_append_array_begin(bson_t* dst, const char* key, int key_len, bson_t* sub) {
#if BSON_CHECK_VERSION(2, 3, 0)
    return bson_append_array_unsafe_begin(dst, key, key_len, sub);
#else
    return bson_append_array_begin(dst, key, key_len, sub);
#endif
}

//! appends the elements of a document to another, with each text masked with the credentials of a client
void qore_mongo_mask_bson(bson_iter_t* iter, bson_t* dst, const QoreMongoErrorMask& mask) {
    while (bson_iter_next(iter)) {
        const char* key = bson_iter_key(iter);
        int key_len = static_cast<int>(bson_iter_key_len(iter));
        if (BSON_ITER_HOLDS_UTF8(iter)) {
            uint32_t len = 0;
            const char* value = bson_iter_utf8(iter, &len);
            std::string masked = mask.maskLog(std::string(value, len));
            bson_append_utf8(dst, key, key_len, masked.c_str(), static_cast<int>(masked.size()));
        } else if (BSON_ITER_HOLDS_DOCUMENT(iter) || BSON_ITER_HOLDS_ARRAY(iter)) {
            bool array = BSON_ITER_HOLDS_ARRAY(iter);
            bson_iter_t child;
            bson_t sub;
            if (!bson_iter_recurse(iter, &child)) {
                continue;
            }
            if (!(array ? qore_mongo_append_array_begin(dst, key, key_len, &sub)
                    : bson_append_document_begin(dst, key, key_len, &sub))) {
                // not appended (the document would be too large): the element is left out
                continue;
            }
            // the sub-document is ended also if masking fails, so that the document can be destroyed
            try {
                qore_mongo_mask_bson(&child, &sub, mask);
            } catch (...) {
                if (array) {
                    bson_append_array_end(dst, &sub);
                } else {
                    bson_append_document_end(dst, &sub);
                }
                throw;
            }
            if (array) {
                bson_append_array_end(dst, &sub);
            } else {
                bson_append_document_end(dst, &sub);
            }
        } else {
            // no text: a number, a flag, an identifier
            bson_append_iter(dst, key, key_len, iter);
        }
    }
}

//! writes a structured log entry of the driver as libmongoc's default handler does, with each of its texts masked
//! with the credentials of the entry's client, whose mask is the user data (qoretechnologies/qore#8944)
void BSON_CALL qore_mongo_structured_log_handler(const mongoc_structured_log_entry_t* entry, void* user_data) {
    const QoreMongoErrorMask* mask = static_cast<const QoreMongoErrorMask*>(user_data);
    assert(mask);
    const char* level = mongoc_structured_log_get_level_name(mongoc_structured_log_entry_get_level(entry));
    const char* component = mongoc_structured_log_get_component_name(
        mongoc_structured_log_entry_get_component(entry));
    std::string line = "MONGODB_LOG ";
    try {
        line += level ? level : "?";
        line += ' ';
        line += component ? component : "?";
        line += ' ';
        BsonHolder message(mongoc_structured_log_entry_message_as_bson(entry));
        if (!message.get()) {
            return;
        }
        BsonHolder masked(bson_new());
        bson_iter_t iter;
        if (!bson_iter_init(&iter, message.get())) {
            return;
        }
        qore_mongo_mask_bson(&iter, masked.get(), *mask);
        std::unique_ptr<char, BsonFreeDeleter> json(bson_as_relaxed_extended_json(masked.get(), nullptr));
        if (!json) {
            return;
        }
        line += json.get();
        line += '\n';
        FILE* stream = qore_mongo_structured_log_stream();
        fputs(line.c_str(), stream);
        fflush(stream);
    } catch (...) {
        // no exception leaves the driver's callback; the entry is reported without allocating memory
        fputs("MONGODB_LOG ", stderr);
        fputs(level ? level : "?", stderr);
        fputs(" (entry not shown: it could not be masked)\n", stderr);
    }
}
}

#endif

bool qore_mongo_set_structured_log_handler(mongoc_client_t* client, const QoreMongoErrorMask* mask) {
#if MONGOC_CHECK_VERSION(1, 30, 0)
    // the levels and the length of documents that the environment gives, as libmongoc's default options have them
    std::unique_ptr<mongoc_structured_log_opts_t, StructuredLogOptsDeleter> opts(mongoc_structured_log_opts_new());
    if (!opts) {
        return false;
    }
    mongoc_structured_log_opts_set_max_levels_from_env(opts.get());
    mongoc_structured_log_opts_set_max_document_length_from_env(opts.get());
    // the options are the client's own: its mask is the handler's user data, which the client's entries are masked
    // with
    mongoc_structured_log_opts_set_handler(opts.get(), qore_mongo_structured_log_handler,
        const_cast<QoreMongoErrorMask*>(mask));
    return mongoc_client_set_structured_log_opts(client, opts.get());
#else
    // no structured log to mask
    (void)client;
    (void)mask;
    return true;
#endif
}

//! the stream type of the module's socket stream; libmongoc's own types are small numbers
static constexpr int QORE_MONGO_SOCKET_STREAM_TYPE = 100;

//! A libmongoc stream on a socket of the module's own whose waits end as soon as the thread is cancelled
/** libmongoc's own socket stream waits inside libmongoc on a descriptor that its public API does not expose, so a
    wait could only notice a cancellation request at a periodic timeout.  This stream owns its (non-blocking)
    descriptor and waits with qore_cancellable_poll(), which a cancellation request or program interrupt ends at
    once.  libmongoc's TLS stream is stacked on it for TLS connections, and libmongoc's mongoc_stream_poll() calls
    the poll function of the root stream, which is this one, also for TLS streams.
*/
typedef struct {
    mongoc_stream_t vtable;     //!< must be first: the stream vtable
    int fd;                     //!< the socket, or -1 once closed
    int last_errno;             //!< the errno of the last failed I/O, for timed_out() and should_retry()
} qore_socket_stream_t;

//! returns the absolute deadline in microseconds for a libmongoc timeout: -1 for none, 0 for "do not wait"
static int64 qore_mongo_expiration(int32_t timeout_msec) {
    if (timeout_msec < 0) {
        return -1;
    }
    if (!timeout_msec) {
        return 0;
    }
    return q_get_monotonic_us() + static_cast<int64>(timeout_msec) * 1000;
}

//! returns the milliseconds remaining until a deadline from qore_mongo_expiration() for poll()
static int qore_mongo_remaining_ms(int64 expire_at) {
    if (expire_at < 0) {
        return -1;
    }
    if (!expire_at) {
        return 0;
    }
    int64 remaining_us = expire_at - q_get_monotonic_us();
    return remaining_us <= 0 ? 0 : static_cast<int>((remaining_us + 999) / 1000);
}

//! Waits for a descriptor; the wait ends at once when the thread is cancelled or its Program is interrupted
/** @return 0 if the descriptor is ready, -1 with errno set otherwise: \c ETIMEDOUT on timeout, \c EINTR if the
    thread was cancelled or interrupted (the request stays pending and is raised at the next cancellation point)
*/
static int qore_mongo_wait(int fd, short events, int64 expire_at, const char* operation) {
    struct pollfd pfd = {fd, events, 0};
    ExceptionSink xsink;
    int rc = qore_cancellable_poll(&pfd, 1, qore_mongo_remaining_ms(expire_at), &xsink, operation);
    if (rc == QORE_POLL_CANCELLED) {
        // libmongoc reports errors through errno; the request itself remains pending
        xsink.clear();
        errno = EINTR;
        return -1;
    }
    if (!rc) {
        errno = ETIMEDOUT;
        return -1;
    }
    return rc < 0 ? -1 : 0;
}

static void qore_socket_stream_close_fd(qore_socket_stream_t* s) {
    if (s->fd != -1) {
        close(s->fd);
        s->fd = -1;
    }
}

static void qore_socket_stream_destroy(mongoc_stream_t* stream) {
    qore_socket_stream_t* s = reinterpret_cast<qore_socket_stream_t*>(stream);
    qore_socket_stream_close_fd(s);
    bson_free(s);
}

static int qore_socket_stream_close(mongoc_stream_t* stream) {
    qore_socket_stream_close_fd(reinterpret_cast<qore_socket_stream_t*>(stream));
    return 0;
}

static int qore_socket_stream_flush(mongoc_stream_t* stream) {
    return 0;
}

//! Writes all of the data, or fails; like libmongoc's socket stream
static ssize_t qore_socket_stream_writev(mongoc_stream_t* stream, mongoc_iovec_t* iov, size_t iovcnt,
        int32_t timeout_msec) {
    qore_socket_stream_t* s = reinterpret_cast<qore_socket_stream_t*>(stream);
    if (s->fd == -1) {
        errno = s->last_errno = EBADF;
        return -1;
    }
    int64 expire_at = qore_mongo_expiration(timeout_msec);
    ssize_t total = 0;
    for (size_t i = 0; i < iovcnt; ++i) {
        const char* buf = static_cast<const char*>(iov[i].iov_base);
        size_t off = 0;
        while (off < iov[i].iov_len) {
#ifdef MSG_NOSIGNAL
            ssize_t n = send(s->fd, buf + off, iov[i].iov_len - off, MSG_NOSIGNAL);
#else
            ssize_t n = send(s->fd, buf + off, iov[i].iov_len - off, 0);
#endif
            if (n >= 0) {
                off += n;
                total += n;
                continue;
            }
            if (errno == EINTR) {
                continue;
            }
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && expire_at
                && !qore_mongo_wait(s->fd, POLLOUT, expire_at, "MongoDB write")) {
                continue;
            }
            s->last_errno = errno;
            return -1;
        }
    }
    s->last_errno = 0;
    return total;
}

//! Reads until at least \a min_bytes have been read; like libmongoc's socket stream
static ssize_t qore_socket_stream_readv(mongoc_stream_t* stream, mongoc_iovec_t* iov, size_t iovcnt,
        size_t min_bytes, int32_t timeout_msec) {
    qore_socket_stream_t* s = reinterpret_cast<qore_socket_stream_t*>(stream);
    if (s->fd == -1) {
        errno = s->last_errno = EBADF;
        return -1;
    }
    int64 expire_at = qore_mongo_expiration(timeout_msec);
    ssize_t total = 0;
    for (size_t i = 0; i < iovcnt; ++i) {
        char* buf = static_cast<char*>(iov[i].iov_base);
        size_t off = 0;
        while (off < iov[i].iov_len) {
            ssize_t n = recv(s->fd, buf + off, iov[i].iov_len - off, 0);
            if (n > 0) {
                off += n;
                total += n;
                if (static_cast<size_t>(total) >= min_bytes) {
                    s->last_errno = 0;
                    return total;
                }
                continue;
            }
            if (!n) {
                // the peer closed the connection
                if (static_cast<size_t>(total) >= min_bytes) {
                    return total;
                }
                errno = s->last_errno = ECONNRESET;
                return -1;
            }
            if (errno == EINTR) {
                continue;
            }
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && expire_at
                && !qore_mongo_wait(s->fd, POLLIN, expire_at, "MongoDB read")) {
                continue;
            }
            s->last_errno = errno;
            if (static_cast<size_t>(total) >= min_bytes && total) {
                return total;
            }
            return -1;
        }
    }
    s->last_errno = 0;
    return total;
}

static int qore_socket_stream_setsockopt(mongoc_stream_t* stream, int level, int optname, void* optval,
        mongoc_socklen_t optlen) {
    qore_socket_stream_t* s = reinterpret_cast<qore_socket_stream_t*>(stream);
    if (s->fd == -1) {
        errno = EBADF;
        return -1;
    }
    return setsockopt(s->fd, level, optname, optval, optlen);
}

//! Returns true if the connection has been closed by the peer or has failed
static bool qore_socket_stream_check_closed(mongoc_stream_t* stream) {
    qore_socket_stream_t* s = reinterpret_cast<qore_socket_stream_t*>(stream);
    if (s->fd == -1) {
        return true;
    }
    struct pollfd pfd = {s->fd, POLLIN, 0};
    int rc;
    while ((rc = poll(&pfd, 1, 0)) < 0 && errno == EINTR) {
    }
    if (rc < 0) {
        return true;
    }
    if (!rc) {
        return false;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        return true;
    }
    char c;
    ssize_t n;
    while ((n = recv(s->fd, &c, 1, MSG_PEEK)) < 0 && errno == EINTR) {
    }
    if (!n) {
        return true;
    }
    return n < 0 && errno != EAGAIN && errno != EWOULDBLOCK;
}

//! Polls the module's socket streams; called by mongoc_stream_poll() with the root streams
static ssize_t qore_socket_stream_poll(mongoc_stream_poll_t* streams, size_t nstreams, int32_t timeout) {
    struct pollfd local_pfds[4];
    std::vector<struct pollfd> heap_pfds;
    struct pollfd* pfds = local_pfds;
    if (nstreams > sizeof local_pfds / sizeof local_pfds[0]) {
        try {
            heap_pfds.resize(nstreams);
        } catch (std::bad_alloc&) {
            errno = ENOMEM;
            return -1;
        }
        pfds = heap_pfds.data();
    }
    for (size_t i = 0; i < nstreams; ++i) {
        assert(streams[i].stream->type == QORE_MONGO_SOCKET_STREAM_TYPE);
        pfds[i].fd = reinterpret_cast<qore_socket_stream_t*>(streams[i].stream)->fd;
        pfds[i].events = static_cast<short>(streams[i].events);
        pfds[i].revents = 0;
    }
    ExceptionSink xsink;
    int rc = qore_cancellable_poll(pfds, static_cast<unsigned>(nstreams), timeout < 0 ? -1 : timeout, &xsink,
        "MongoDB poll");
    if (rc == QORE_POLL_CANCELLED) {
        // libmongoc's async loop (the topology scanner, which runs the connection handshake) treats a failed poll
        // as nothing ready and polls again until the command's own timeout, so failing here would spin until
        // then; reporting every stream as failed ends its commands at once, and their I/O then fails with EINTR
        // (the request stays pending and is raised at the next cancellation point)
        xsink.clear();
        for (size_t i = 0; i < nstreams; ++i) {
            streams[i].revents = POLLERR | POLLHUP;
        }
        return static_cast<ssize_t>(nstreams);
    }
    if (rc > 0) {
        for (size_t i = 0; i < nstreams; ++i) {
            streams[i].revents = pfds[i].revents;
        }
    }
    return rc;
}

//! A wait that ended because of a cancellation request is not a timeout
static bool qore_socket_stream_timed_out(mongoc_stream_t* stream) {
    if (qore_check_cancel(nullptr, "MongoDB I/O")) {
        return false;
    }
    return reinterpret_cast<qore_socket_stream_t*>(stream)->last_errno == ETIMEDOUT;
}

//! An operation that was cancelled is never retried
static bool qore_socket_stream_should_retry(mongoc_stream_t* stream) {
    if (qore_check_cancel(nullptr, "MongoDB I/O")) {
        return false;
    }
    int e = reinterpret_cast<qore_socket_stream_t*>(stream)->last_errno;
    return e == EAGAIN || e == EWOULDBLOCK;
}

//! Creates a stream that takes ownership of a connected non-blocking socket
static mongoc_stream_t* qore_socket_stream_new(int fd) {
    qore_socket_stream_t* s = static_cast<qore_socket_stream_t*>(bson_malloc0(sizeof(qore_socket_stream_t)));
    s->vtable.type = QORE_MONGO_SOCKET_STREAM_TYPE;
    s->vtable.destroy = qore_socket_stream_destroy;
    s->vtable.close = qore_socket_stream_close;
    s->vtable.flush = qore_socket_stream_flush;
    s->vtable.writev = qore_socket_stream_writev;
    s->vtable.readv = qore_socket_stream_readv;
    s->vtable.setsockopt = qore_socket_stream_setsockopt;
    // no get_base_stream function: this is the root stream (mongoc_stream_get_root_stream() stops at a stream
    // without one)
    s->vtable.check_closed = qore_socket_stream_check_closed;
    s->vtable.poll = qore_socket_stream_poll;
    s->vtable.timed_out = qore_socket_stream_timed_out;
    s->vtable.should_retry = qore_socket_stream_should_retry;
    s->fd = fd;
    return reinterpret_cast<mongoc_stream_t*>(s);
}

//! Connects a new non-blocking, close-on-exec socket; the wait ends at once on cancellation
/** @return the connected socket, or -1 with errno set (\c EINTR if the thread was cancelled or interrupted)
*/
static int qore_mongo_connect(const struct sockaddr* sa, mongoc_socklen_t addrlen, int32_t timeout_msec) {
    // the module's own socket: close-on-exec from its creation on, so that no program that another thread starts
    // inherits it (qore#8844), and never on a standard descriptor number (qore#8540)
    int fd = q_socket_cloexec(sa->sa_family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return -1;
    }
    // closes the socket unless it is released
    struct FdHolder {
        int fd;
        ~FdHolder() {
            if (fd != -1) {
                int err = errno;
                close(fd);
                errno = err;
            }
        }
    } holder{fd};

    int flflags = fcntl(fd, F_GETFL);
    if (flflags < 0 || fcntl(fd, F_SETFL, flflags | O_NONBLOCK) < 0) {
        return -1;
    }
    int one = 1;
    // the same options as libmongoc's own sockets; failures are not fatal, as there
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif

    if (connect(fd, sa, addrlen)) {
        if (errno != EINPROGRESS && errno != EINTR) {
            return -1;
        }
        if (qore_mongo_wait(fd, POLLOUT, qore_mongo_expiration(timeout_msec), "MongoDB connection")) {
            return -1;
        }
        int so_error = 0;
        socklen_t len = sizeof so_error;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len)) {
            return -1;
        }
        if (so_error) {
            errno = so_error;
            return -1;
        }
    }
    holder.fd = -1;
    return fd;
}

static const QoreHashNode* qore_mongo_get_hash(const QoreValue& v) {
    return v.getType() == NT_HASH ? v.get<const QoreHashNode>() : nullptr;
}

// note: the value can be held in inline short string storage, which has no QoreStringNode, so the
// node value helper is used to materialize such values; the caller owns the returned reference
static QoreStringNode* qore_mongo_get_hash_string_value(const QoreHashNode& h, const char* key) {
    QoreValue v = h.getKeyValue(key);
    if (v.getType() != NT_STRING) {
        return nullptr;
    }
    return QoreStringNodeValueHelper(v).getReferencedValue();
}

static int qore_mongo_get_hash_int_value(const QoreHashNode& h, const char* key, int def = 0) {
    QoreValue v = h.getKeyValue(key);
    return v.isNullOrNothing() ? def : static_cast<int>(v.getAsBigInt());
}

static int qore_mongo_addrinfo_hash_to_sockaddr(const QoreHashNode& h, uint16_t default_port,
        struct sockaddr_storage& addr, mongoc_socklen_t& addrlen) {
    SimpleRefHolder<QoreStringNode> address(qore_mongo_get_hash_string_value(h, "address"));
    if (!address) {
        return -1;
    }

    int family = qore_mongo_get_hash_int_value(h, "family", AF_UNSPEC);
    uint16_t port = static_cast<uint16_t>(qore_mongo_get_hash_int_value(h, "port", default_port));
    memset(&addr, 0, sizeof(addr));

    if (family == AF_INET) {
        struct sockaddr_in* in = reinterpret_cast<struct sockaddr_in*>(&addr);
        in->sin_family = AF_INET;
        in->sin_port = htons(port);
        if (inet_pton(AF_INET, address->c_str(), &in->sin_addr) != 1) {
            return -1;
        }
        addrlen = sizeof(struct sockaddr_in);
        return 0;
    }
    if (family == AF_INET6) {
        struct sockaddr_in6* in6 = reinterpret_cast<struct sockaddr_in6*>(&addr);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons(port);
        if (inet_pton(AF_INET6, address->c_str(), &in6->sin6_addr) != 1) {
            return -1;
        }
        addrlen = sizeof(struct sockaddr_in6);
        return 0;
    }

    return -1;
}

// note: the description can be held in inline short string storage, which has no QoreStringNode;
// the bytes are copied out because the data helper's buffer does not outlive this call
static std::string qore_mongo_exception_desc(ExceptionSink& xsink, const char* fallback) {
    QoreStringDataHelper desc(xsink.getExceptionDesc());
    return desc ? std::string(desc.c_str(), desc.size()) : std::string(fallback);
}

// applies the TLS options the URI carries over libmongoc's defaults
/** This initiator is installed with mongoc_client_set_stream_initiator(), which replaces
    libmongoc's own initiator and with it the code that reads these options out of the URI, so an
    option a user wrote in the connection string would otherwise have no effect at all.
*/
static void qore_mongo_apply_uri_tls_opts(const mongoc_uri_t* uri, mongoc_ssl_opt_t& opt) {
    if (const char* v = mongoc_uri_get_option_as_utf8(uri, MONGOC_URI_TLSCERTIFICATEKEYFILE, nullptr)) {
        opt.pem_file = v;
    }
    if (const char* v = mongoc_uri_get_option_as_utf8(uri, MONGOC_URI_TLSCERTIFICATEKEYFILEPASSWORD,
            nullptr)) {
        opt.pem_pwd = v;
    }
    if (const char* v = mongoc_uri_get_option_as_utf8(uri, MONGOC_URI_TLSCAFILE, nullptr)) {
        opt.ca_file = v;
    }

    // "tlsInsecure" is the documented shorthand for both of the checks below
    bool insecure = mongoc_uri_get_option_as_bool(uri, MONGOC_URI_TLSINSECURE, false);
    opt.weak_cert_validation = insecure
        || mongoc_uri_get_option_as_bool(uri, MONGOC_URI_TLSALLOWINVALIDCERTIFICATES, false);
    opt.allow_invalid_hostname = insecure
        || mongoc_uri_get_option_as_bool(uri, MONGOC_URI_TLSALLOWINVALIDHOSTNAMES, false);
}

const char* qore_mongo_check_uri_tls_files(const mongoc_uri_t* uri, ExceptionSink* xsink) {
    // a policy check honors an active policy barrier
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (!smh) {
        return nullptr;
    }
    // the deprecated ssl* names are given as well, in case the URI parser keeps them as given
    static const char* const tls_file_options[] = {
        MONGOC_URI_TLSCAFILE,
        MONGOC_URI_TLSCERTIFICATEKEYFILE,
        MONGOC_URI_SSLCERTIFICATEAUTHORITYFILE,
        MONGOC_URI_SSLCLIENTCERTIFICATEKEYFILE,
    };
    for (const char* option : tls_file_options) {
        const char* path = mongoc_uri_get_option_as_utf8(uri, option, nullptr);
        if (path && !smh->checkFilesystemAccess(path, QSEC_READ, xsink)) {
            return option;
        }
    }
    return nullptr;
}

const char* qore_mongo_driver_connection_reason(const mongoc_uri_t* uri) {
    const char* mech = mongoc_uri_get_auth_mechanism(uri);
    if (!mech) {
        return nullptr;
    }
    if (!qore_ascii_strcasecmp(mech, "MONGODB-AWS")) {
        // with no access key and secret in the URI, libmongoc fetches the credentials over HTTP from the endpoints
        // that the environment names, or from the container and instance metadata endpoints
        if (!mongoc_uri_get_username(uri) || !mongoc_uri_get_password(uri)) {
            return "authMechanism MONGODB-AWS without credentials in the connection string (the driver fetches "
                "credentials from the environment's endpoints itself)";
        }
        return nullptr;
    }
    if (!qore_ascii_strcasecmp(mech, "MONGODB-OIDC")) {
        // an ENVIRONMENT makes libmongoc fetch tokens from the token endpoints of the cloud environment itself
        bson_t props;
        if (mongoc_uri_get_mechanism_properties(uri, &props)) {
            bson_iter_t it;
            bool env = bson_iter_init(&it, &props) && bson_iter_find_case(&it, "ENVIRONMENT");
            bson_destroy(&props);
            if (env) {
                return "authMechanism MONGODB-OIDC with an ENVIRONMENT (the driver fetches tokens from the "
                    "environment's endpoints itself)";
            }
        }
        return nullptr;
    }
    return nullptr;
}

const char* qore_mongo_gssapi_reason(const mongoc_uri_t* uri, QoreSandboxManager* sm,
        bool client_created_in_sandbox, ExceptionSink* xsink) {
    const char* mech = mongoc_uri_get_auth_mechanism(uri);
    if (!mech || qore_ascii_strcasecmp(mech, "GSSAPI")) {
        return nullptr;
    }
    if (client_created_in_sandbox) {
        return "authMechanism GSSAPI (Kerberos uses process credentials and contacts KDCs directly)";
    }
    if (!sm) {
        return nullptr;
    }
    // Host-created client lent to sandboxed code: allowed only when the borrower's network policy is unrestricted
    ReferenceHolder<QoreHashNode> config(sm->network().getConfiguration(xsink), xsink);
    if (*xsink || !config) {
        return "authMechanism GSSAPI (Kerberos contacts the KDCs itself)";
    }
    QoreValue policy = config->getKeyValue("default_policy");
    bool default_allow = false;
    if (policy.getType() == NT_STRING) {
        QoreStringValueHelper policy_str(policy);
        default_allow = !strcmp(policy_str->c_str(), "allow");
    }
    const QoreListNode* allowed_hosts = config->getKeyValue("allowed_hosts").get<const QoreListNode>();
    const QoreListNode* allowed_ports = config->getKeyValue("allowed_ports").get<const QoreListNode>();
    bool unrestricted = default_allow
        && (!allowed_hosts || allowed_hosts->empty())
        && (!allowed_ports || allowed_ports->empty())
        && !config->getKeyValue("allowed_ranges_count").getAsBigInt()
        && !config->getKeyValue("denied_ranges_count").getAsBigInt();
    return unrestricted ? nullptr : "authMechanism GSSAPI with a restricted network policy (Kerberos contacts the "
        "KDCs itself, with no check of the policy)";
}

// the TLS options of libmongoc that mongoc_ssl_opt_t::internal points to: libmongoc's _mongoc_internal_tls_opts_t
// (mongoc-ssl-private.h), which libmongoc does not export; the module's stream initiator replaces libmongoc's, which
// sets them from the URI.  The layout is used only with the libmongoc versions whose private header was checked:
// 1.17.0 to 2.5.9, every release of which has the same two members (1.16 has none); with another version, the
// options are not written, and the TLS connections of sandboxed code, which must not contact OCSP responders, are
// refused (qoretechnologies/qore#6911)
#define QORE_MONGOC_VERSION_NUM (MONGOC_MAJOR_VERSION * 1000000 + MONGOC_MINOR_VERSION * 1000 + MONGOC_MICRO_VERSION)
// QORE_MONGOC_FORCE_UNCHECKED_VERSION builds the code of an unchecked version, to test it
#if QORE_MONGOC_VERSION_NUM >= 1017000 && QORE_MONGOC_VERSION_NUM <= 2005009 \
    && !defined(QORE_MONGOC_FORCE_UNCHECKED_VERSION)
#define QORE_MONGOC_INTERNAL_TLS_OPTS 1
struct qore_mongoc_internal_tls_opts {
    bool tls_disable_certificate_revocation_check;
    bool tls_disable_ocsp_endpoint_check;
};
#endif

mongoc_stream_t* qore_mongo_stream_initiator(
    const mongoc_uri_t* uri,
    const mongoc_host_list_t* host,
    void* user_data,
    bson_error_t* error) {

    // Check for interrupt/cancel before starting connection
    if (qore_check_cancel(nullptr, "MongoDB connection")) {
        bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
            "MongoDB connection interrupted");
        return nullptr;
    }

    // a policy check honors an active policy barrier
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);

    // the policy of the code that created the client, recorded then (qoretechnologies/qore#6911): it applies as well
    // as the policy of the code that uses the client, so that a client made by sandboxed code stays governed by its
    // sandbox when other code uses it
    ExceptionSink creation_xsink;
    ReferenceHolder<QoreSandboxManager> creation_policy(user_data
        ? static_cast<const QoreSandboxCapture*>(user_data)->getPolicyManagerRef() : nullptr, &creation_xsink);
    bool sandboxed = smh || creation_policy;

    // the driver connects by itself or uses process credentials for some authentication mechanisms, through no stream
    // that the module creates and so with no check of the sandbox: they are refused for sandboxed code before anything
    // else is done
    if (sandboxed) {
        const char* reason = qore_mongo_driver_connection_reason(uri);
        // the sandbox of the code that created the client refuses, too
        std::optional<QoreAccessDeciderHelper> decider;
        if (creation_policy) {
            decider.emplace(**creation_policy);
        }
        ExceptionSink gss_xsink;
        if (!reason && creation_policy) {
            reason = qore_mongo_gssapi_reason(uri, *creation_policy, true, &gss_xsink);
        }
        if (!reason && smh) {
            // Host-created client lent to sandboxed code keeps the network-policy rule
            reason = qore_mongo_gssapi_reason(uri, smh.get(), false, &gss_xsink);
        }
        gss_xsink.clear();
        if (reason) {
            // the driver gives the refusal as its own error
            qore_count_access_refusal(QoreAccessKind::Network);
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB connection denied by sandbox: NETWORK-ACCESS-DENIED: %s", reason);
            return nullptr;
        }
    }

    // the TLS files the connection string names are read for each connection on behalf of the calling program, so its
    // sandbox must allow them; they are checked before anything else is done for the connection
    {
        ExceptionSink access_xsink;
        if (const char* option = qore_mongo_check_uri_tls_files(uri, &access_xsink)) {
            // note: bson_set_error() is a varargs function, so the descriptions must be held in named
            // std::strings and passed as const char*
            std::string access_desc = qore_mongo_exception_desc(access_xsink, "filesystem access denied");
            QoreStringDataHelper access_err(access_xsink.getExceptionErr());
            std::string access_err_str = access_err
                ? std::string(access_err.c_str(), access_err.size()) : std::string("FILESYSTEM-ACCESS-DENIED");
            access_xsink.clear();
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB connection denied by sandbox: TLS option '%s': %s: %s", option, access_err_str.c_str(),
                access_desc.c_str());
            return nullptr;
        }
    }

    // Resolve the hostname
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%u", host->port);

    ExceptionSink resolve_xsink;
    ReferenceHolder<QoreListNode> addrs(
        q_getaddrinfo_to_list(&resolve_xsink, host->host, port_str, host->family, 0, SOCK_STREAM), &resolve_xsink);
    if (resolve_xsink || !addrs || addrs->empty()) {
        // note: bson_set_error() is a varargs function, so the description must be held in a
        // named std::string and passed as a const char*
        std::string resolve_desc = resolve_xsink
            ? qore_mongo_exception_desc(resolve_xsink, "name resolution failed")
            : std::string("name resolution returned no addresses");
        bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_NAME_RESOLUTION,
            "Failed to resolve '%s': %s", host->host, resolve_desc.c_str());
        if (resolve_xsink) {
            resolve_xsink.clear();
        }
        return nullptr;
    }

    // Get connect timeout from URI (default 10 seconds)
    int32_t connecttimeoutms = mongoc_uri_get_option_as_int32(uri, MONGOC_URI_CONNECTTIMEOUTMS, 10000);

    // Try each address until we successfully connect
    int fd = -1;
    ConstListIterator ai(*addrs);

    while (ai.next()) {
        const QoreHashNode* addr_info = qore_mongo_get_hash(ai.getValue());
        if (!addr_info) {
            continue;
        }
        struct sockaddr_storage addr;
        mongoc_socklen_t addrlen = 0;
        if (qore_mongo_addrinfo_hash_to_sockaddr(*addr_info, host->port, addr, addrlen)) {
            continue;
        }
        struct sockaddr* sa = reinterpret_cast<struct sockaddr*>(&addr);

        // Check for interrupt/cancel before each connection attempt
        if (qore_check_cancel(nullptr, "MongoDB connection")) {
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB connection interrupted");
            return nullptr;
        }

        // Check network access if sandbox manager is present
        if (smh) {
            ExceptionSink xsink;
            // the host name lets an allowed host pattern apply; the protocol is a sandbox protocol flag
            if (!smh->checkNetworkAccess(host->host, sa, addrlen, QSEC_NET_TCP, &xsink)) {
                // Network access denied by sandbox
                if (xsink) {
                    // the denial is the error of the connection: it is not left in the local sink, which would
                    // report it as unhandled
                    xsink.clear();
                    bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                        "MongoDB connection denied by sandbox: network access restricted");
                    return nullptr;
                }
                // Try next address
                continue;
            }
        }
        // the policy of the code that created the client
        if (creation_policy) {
            ExceptionSink xsink;
            if (!creation_policy->checkNetworkAccess(host->host, sa, addrlen, QSEC_NET_TCP, &xsink)) {
                if (xsink) {
                    xsink.clear();
                    bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                        "MongoDB connection denied by sandbox: network access restricted");
                    return nullptr;
                }
                continue;
            }
        }

        fd = qore_mongo_connect(sa, addrlen, connecttimeoutms);
        if (fd != -1) {
            break;  // Success
        }
        if (errno == EINTR) {
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB connection interrupted");
            return nullptr;
        }
    }

    if (fd == -1) {
        bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
            "Failed to connect to '%s:%u'", host->host, host->port);
        return nullptr;
    }

    // the stream owns the socket from here on
    mongoc_stream_t* base = qore_socket_stream_new(fd);

    // Check if SSL/TLS is required
    if (mongoc_uri_get_tls(uri)) {
        // Check for interrupt/cancel before TLS setup
        if (qore_check_cancel(nullptr, "MongoDB TLS setup")) {
            mongoc_stream_destroy(base);
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB TLS setup interrupted");
            return nullptr;
        }

        // NOTE: the options argument is dereferenced by libmongoc and must not be null; passing
        // nullptr here crashed the process on the first TLS connection, which meant every Atlas
        // cluster (mongodb+srv:// implies TLS) was unreachable.  libmongoc's own default initiator
        // passes the client's options, which it fills in from the URI; this initiator replaces that
        // code path entirely, so the URI's TLS options have to be applied here or they are silently
        // ignored
        mongoc_ssl_opt_t ssl_opt = *mongoc_ssl_opt_get_default();
        qore_mongo_apply_uri_tls_opts(uri, ssl_opt);
#ifdef QORE_MONGOC_INTERNAL_TLS_OPTS
        // the revocation options of the URI, which libmongoc's own initiator sets too; for sandboxed code, OCSP
        // responders are never contacted: the driver connects to the responder that the server's certificate names
        // by itself, with no check of the sandbox (qoretechnologies/qore#6911); a stapled response is still checked
        qore_mongoc_internal_tls_opts tls_internal = {
            mongoc_uri_get_option_as_bool(uri, MONGOC_URI_TLSDISABLECERTIFICATEREVOCATIONCHECK, false),
            sandboxed || mongoc_uri_get_option_as_bool(uri, MONGOC_URI_TLSDISABLEOCSPENDPOINTCHECK, false),
        };
        ssl_opt.internal = &tls_internal;
#else
        // OCSP responder checks cannot be turned off with this libmongoc version: fail closed for sandboxed code
        if (sandboxed) {
            mongoc_stream_destroy(base);
            {
                std::optional<QoreAccessDeciderHelper> decider;
                if (creation_policy) {
                    decider.emplace(**creation_policy);
                }
                qore_count_access_refusal(QoreAccessKind::Network);
            }
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB connection denied by sandbox: NETWORK-ACCESS-DENIED: TLS connections of sandboxed code "
                "are not supported with libmongoc %s, with which the module cannot keep the driver from contacting "
                "OCSP responders itself", MONGOC_VERSION_S);
            return nullptr;
        }
#endif

        mongoc_stream_t* tls_stream = mongoc_stream_tls_new_with_hostname(base, host->host, &ssl_opt, 1);
        if (!tls_stream) {
            mongoc_stream_destroy(base);
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_SOCKET,
                "Failed to create TLS stream for '%s:%u'", host->host, host->port);
            return nullptr;
        }

        // Check for interrupt/cancel before TLS handshake
        if (qore_check_cancel(nullptr, "MongoDB TLS handshake")) {
            mongoc_stream_destroy(tls_stream);
            bson_set_error(error, MONGOC_ERROR_STREAM, MONGOC_ERROR_STREAM_CONNECT,
                "MongoDB TLS handshake interrupted");
            return nullptr;
        }

        // Perform TLS handshake
        if (!mongoc_stream_tls_handshake_block(tls_stream, host->host, 10000, error)) {
            mongoc_stream_destroy(tls_stream);
            return nullptr;
        }

        base = tls_stream;
    }

    return base;
}

void qore_mongo_setup_interruptible_streams(mongoc_client_t* client, const QoreSandboxCapture* creation) {
    qore_mongo_set_log_handler();
    // the initiator gets the policy of the code that created the client (qoretechnologies/qore#6911)
    mongoc_client_set_stream_initiator(client, qore_mongo_stream_initiator,
        const_cast<QoreSandboxCapture*>(creation));
}
