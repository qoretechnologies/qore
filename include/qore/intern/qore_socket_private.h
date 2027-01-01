/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_socket_private.h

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

#ifndef _QORE_QORE_SOCKET_PRIVATE_H
#define _QORE_QORE_SOCKET_PRIVATE_H

#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_string_private.h"
#include "qore/AbstractPollState.h"
#include "qore/QoreSocket.h"
#include "qore/InputStream.h"
#include "qore/OutputStream.h"
#include "qore/QoreSandboxManager.h"
#include "qore/QoreStringNode.h"
#include "qore/QoreThreadLock.h"

#include "qore/intern/SSLSocketHelper.h"
#include "qore/intern/QoreOpenSSLErrorScope.h"
#include "qore/intern/QC_SSLTrustStore.h"
#include "qore/intern/QC_Queue.h"
#include "qore/intern/CompressionTransforms.h"
#include "qore/intern/QC_SocketPollOperationBase.h"

#include "qore/intern/Http2Session.h"
// NOTE: QuicSession.h pulls in ngtcp2, nghttp3, and OpenSSL headers transitively.
// A forward declaration would suffice for the shared_ptr members, but the inline
// methods (addQuicSession, etc.) call QuicSession::getSessionId() and need the
// full definition.  With single-compilation-unit builds this is not a concern.
#include "qore/intern/QuicSession.h"
#include "qore/intern/QoreDatagramDispatcher.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreHttpBodyCharset.h"
#include "qore/intern/QoreConnectionDestinations.h"
#include "qore/intern/SseEventFramer.h"
#include "qore/intern/QoreForkHandlers.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#ifdef DEBUG
#include <condition_variable>
#include <mutex>
#endif
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>
#include <strings.h>
#include <sys/time.h>
#ifndef _Q_WINDOWS
// dup3(), fcntl() and their flags of the inert socket of a connection attempt (see makeInertLocked())
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <ares.h>
#include <ares_version.h>

// ares_channel_t was exposed publicly in c-ares 1.22.0 (Oct 2023). On older
// releases (e.g. Debian 12 ships 1.18.1) only `ares_channel` exists, which is
// itself a typedef for `struct ares_channeldata *`. Provide the missing struct
// alias so code can use `ares_channel_t*` uniformly.
#if ARES_VERSION < 0x011600
typedef struct ares_channeldata ares_channel_t;
#endif

#ifdef DARWIN
#include <sys/event.h>
#endif

#include <openssl/ssl.h>
#include <openssl/err.h>

#if defined HAVE_POLL
#include <poll.h>
#elif defined HAVE_SYS_SELECT_H
#include <sys/select.h>
#elif (defined _WIN32 || defined __WIN32__) && ! defined __CYGWIN__
#define HAVE_SELECT 1
#else
#error no async socket I/O APIs available
#endif

#ifndef DEFAULT_SOCKET_BUFSIZE
#define DEFAULT_SOCKET_BUFSIZE (64 * 1024)
#endif

//! Returns the DER bytes of an X.509 certificate in \a der; returns -1 if they cannot be encoded
DLLLOCAL int q_ssl_get_cert_der(X509* cert, std::string& der);

//! Returns a new string with the certificate of the given DER bytes in PEM format, or nullptr if it cannot be encoded
DLLLOCAL QoreStringNode* q_ssl_get_cert_pem(const std::string& der);

//! Gets the DER bytes of a certificate to pin from a value given by Qore code (qore#8723)
/** @param v an @ref Qore::SSLCertificate "SSLCertificate" object, a string with a certificate in PEM format (the first
    certificate of the string is taken), or a binary value with a certificate in DER format
    @param der the DER bytes of the certificate, if the value is valid
    @param err the code of the exception raised for an invalid value
    @param what what the value is given for, for the description of the exception
    (ex: \c "Socket::setSslPinnedCertificate()")
    @param xsink for the exception raised for an invalid value; its description gives no part of the value

    @return 0 for success, -1 if the value is not valid (exception raised)
*/
DLLLOCAL int q_ssl_get_pinned_cert_der(const QoreValue& v, std::string& der, const char* err, const char* what,
        ExceptionSink* xsink);

//! The default maximum size in bytes of an HTTP/1.x header section, of a chunked body trailer section and of a chunk
//! size line (qore#6867)
/** The limit is the size of the text as received, with the line ends.  It can be changed per socket with
    Socket::setMaxHeaderSize().
*/
#ifndef QORE_MAX_HEADER_SIZE
#define QORE_MAX_HEADER_SIZE 65536
#endif

//! The default maximum size in bytes of a line that a client of a line-based protocol (IMAP, POP3, SMTP, FTP) reads,
//! or that any reader reads until a line terminator ("\n" or "\r\n") (qore#6914)
/** The limit is the size of the line as received, with the line end.  It can be changed per socket with
    Socket::setMaxLineSize().
*/
#ifndef QORE_MAX_LINE_SIZE
#define QORE_MAX_LINE_SIZE (1024 * 1024)
#endif

#define CHF_HTTP11  (1 << 0)
#define CHF_PROCESS (1 << 1)
#define CHF_REQUEST (1 << 2)

#ifndef DEFAULT_SOCKET_MIN_THRESHOLD_BYTES
#define DEFAULT_SOCKET_MIN_THRESHOLD_BYTES 1024
#endif

static constexpr int SOCK_POLLIN    = (1 << 0);
static constexpr int SOCK_POLLOUT   = (1 << 1);
static constexpr int SOCK_POLLERR   = (1 << 2);
static constexpr int SOCK_POLLTIMER = (1 << 3);

struct qore_socket_private;
class QoreFuture;
#include "qore/intern/HttpFastRoutes.h"

DLLLOCAL void concat_target(QoreString& str, const struct sockaddr *addr, const char* type = "target");
DLLLOCAL int qore_socket_exec_close_private(qore_socket_private* priv);

#ifndef _Q_WINDOWS
//! Raises \a err and returns -1 if a UNIX socket path does not fit a socket address with its terminator (issue #6910)
DLLLOCAL int qore_socket_check_unix_path(const char* path, const char* err, ExceptionSink* xsink);
#endif

//! Appends data received to an HTTP message body (the binary body, or the string body if \a body_bin is nullptr)
/** The size of a body comes from the peer, so a body that cannot grow fails the read without ending the process or
    losing data silently (issue 7417)

    @return 0 for OK, -1 if the memory could not be allocated (a SOCKET-RECV-ERROR exception is raised; the body is
    unchanged)
*/
DLLLOCAL int qore_socket_append_http_body(ExceptionSink* xsink, BinaryNode* body_bin, QoreString* body_str,
        const void* data, size_t size);

DLLLOCAL int do_read_error(ssize_t rc, const char* method_name, int timeout_ms, ExceptionSink* xsink);
DLLLOCAL int sock_get_raw_error();
#if defined(DEBUG) && !defined(_Q_WINDOWS)
//! Debug builds: sets errno to qore_dbg_errno_after_connect_close if it is not 0
DLLLOCAL void qore_socket_dbg_errno_after_connect_close();
#endif

class QoreSandboxManager;
class QoreSocketObject;

//! Waits until a client stream has no data buffered to be sent (HTTP/2, or HTTP/3 on the socket's first QUIC session)
/** With HTTP/2, the data has been written to the connection; with HTTP/3, the peer has acknowledged it.

    @return 0 if the stream has no data buffered to be sent (or the stream or the session is gone), 1 if the wait timed
    out, -1 if an exception was raised (\c HTTP2-ERROR or \c QUIC-ERROR without a session)
*/
//! Returns the bytes of an HTTP/2 stream's buffered data that nghttp2 has taken so far (never decreases)
/** @return the byte count, -1 if the session is closed or the stream is gone, or if an exception was raised
*/
DLLLOCAL int qore_socket_object_quic_set_input_stream_send_bound(QoreSocketObject* s, int64_t session_id,
    int64_t min_rate, int64_t window_ms, int64_t stall_ms, ExceptionSink* xsink);
DLLLOCAL int qore_socket_object_h2_set_input_stream_send_bound(QoreSocketObject* s, int64_t min_rate,
    int64_t window_ms, int64_t stall_ms, ExceptionSink* xsink);
//! Checks the minimum rate of an HTTP/2 connection for a send of a handler thread that waits (qore#7280)
/** @return 1 if the send must end for the rate, 0 if not, -1 with an exception raised
*/
DLLLOCAL int qore_socket_object_h2_check_stream_send_rate(QoreSocketObject* s, int64_t stream_id, bool waiting,
    int64_t min_rate, int64_t window_ms, ExceptionSink* xsink);
//! Checks the minimum rate of a QUIC connection for a send of a handler thread that waits (qore#7280)
/** @return 1 if the send must end for the rate, 0 if not, -1 with an exception raised
*/
DLLLOCAL int qore_socket_object_quic_check_stream_send_rate(QoreSocketObject* s, int64_t session_id,
    int64_t stream_id, bool waiting, int64_t min_rate, int64_t window_ms, ExceptionSink* xsink);
DLLLOCAL int64_t qore_socket_object_h2_stream_taken(QoreSocketObject* s, int64_t stream_id, ExceptionSink* xsink);
//! Checks if a server's WebSocket stream over HTTP/2 had no data to read for a time; see HttpClientIdleCheck
/** Wakes the connection if it must read again before this can be said.

    @return true, false, or nothing if it cannot be said yet; nothing also with an exception raised
*/
DLLLOCAL QoreValue qore_socket_object_h2_stream_idle(QoreSocketObject* s, int64_t stream_id, int64_t since_us,
    int64_t idle_us, ExceptionSink* xsink);
//! The same as qore_socket_object_h2_stream_idle() for a stream of a QUIC session
DLLLOCAL QoreValue qore_socket_object_quic_stream_idle(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
    int64_t since_us, int64_t idle_us, ExceptionSink* xsink);
//! Returns the minimum send rate of the HTTP/2 connection in bytes per second (0: none), or its check interval in
//! milliseconds (-1: no rate) with \a check_interval (qore#7280)
/** @return the value, or -1 with an exception raised (no HTTP/2 session)
*/
DLLLOCAL int64_t qore_socket_object_h2_send_rate_info(QoreSocketObject* s, bool check_interval, ExceptionSink* xsink);
//! Returns the minimum send rate of a QUIC connection in bytes per second (0: none), or its check interval in
//! milliseconds (-1: no rate) with \a check_interval (qore#7280)
/** @return the value, or -1 with an exception raised (no such QUIC session)
*/
DLLLOCAL int64_t qore_socket_object_quic_send_rate_info(QoreSocketObject* s, int64_t session_id,
    bool check_interval, ExceptionSink* xsink);

//! Returns the bytes of a client stream's data that the peer has acknowledged on the socket's first QUIC session
/** @return the byte count (never decreases), -1 if the session or the stream's data record is gone, or if an
    exception was raised
*/
DLLLOCAL int64_t qore_socket_object_quic_client_stream_acked(QoreSocketObject* s, int64_t stream_id,
        ExceptionSink* xsink);

//! Returns the bytes of a server-side HTTP/3 stream's data that the peer has acknowledged (never decreases)
/** @return the byte count, -1 if the stream has no data record or the session is gone, or if an exception was raised
*/
DLLLOCAL int64_t qore_socket_object_quic_stream_acked(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink);

//! Returns the bytes that wait in the send buffer of an HTTP/2 stream
/** @return the byte count, -1 if the stream or the session is gone, or if an exception was raised
*/
DLLLOCAL int64_t qore_socket_object_h2_stream_buffered(QoreSocketObject* s, int64_t stream_id, ExceptionSink* xsink);
//! Returns the bytes of a server-side HTTP/3 stream's data that the peer has not acknowledged
/** @return the byte count, -1 if the stream has no data record or the session is gone, or if an exception was raised
*/
DLLLOCAL int64_t qore_socket_object_quic_stream_buffered(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink);

DLLLOCAL int qore_socket_object_wait_stream_flushed(QoreSocketObject* s, bool http2, int64_t stream_id, int timeout_ms,
        ExceptionSink* xsink);
//! Returns a reference to the sandbox manager whose network policy applies to the calling thread, or nullptr
/** Socket operations run on async I/O threads without a Program, so every operation that accesses the network
    resolves the manager on the thread that creates it and keeps it for its checks.
*/
DLLLOCAL QoreSandboxManager* qore_socket_ref_policy_sandbox_manager();
#ifdef DEBUG
//! Makes the policy lookups of the thread find no policy while it exists (dbg_sandbox_drop_policy(), #6913, #6942)
class QoreSandboxDbgDropPolicyHelper {
public:
    DLLLOCAL QoreSandboxDbgDropPolicyHelper();
    DLLLOCAL ~QoreSandboxDbgDropPolicyHelper();
    QoreSandboxDbgDropPolicyHelper(const QoreSandboxDbgDropPolicyHelper&) = delete;
    QoreSandboxDbgDropPolicyHelper& operator=(const QoreSandboxDbgDropPolicyHelper&) = delete;
private:
    bool old;
};
#endif
//! Opens the socket in the given family and type if necessary and binds it to the given numeric address
/** Runs no resolution and waits for nothing, so it can be called on an async I/O thread, by the operation that
    drives the socket (with the lock of its socket object held, if it has one).  The bind is checked against the
    network policy of the sandbox manager, if any.

    @param s the socket
    @param family the address family of the socket
    @param addr the numeric address to bind to
    @param size the size of \a addr
    @param sock_type the socket type (ex: \c SOCK_DGRAM)
    @param protocol the protocol of the socket
    @param sandbox_manager the sandbox manager whose network policy governs the bind, if any
    @param xsink raises \c NETWORK-ACCESS-DENIED if the policy denies the bind

    @return 0 for success, -1 for error; a failed bind closes the socket and leaves its error number in errno without
    raising an exception
*/
DLLLOCAL int qore_socket_bind_family_sockaddr_direct(QoreSocket* s, int family, const struct sockaddr* addr, int size,
    int sock_type, int protocol, QoreSandboxManager* sandbox_manager, ExceptionSink* xsink);

//! Binds a socket descriptor so that, on macOS, a socket on all interfaces never shares its port with an IPv4 socket
/** A socket on all interfaces shares its port with any socket bound to a more specific address of the same port,
    which receives the clients of that address instead.  Linux refuses a bind on all interfaces of a port that another
    socket uses for IPv4, and a port that it assigns is free for IPv4.  macOS allows the bind of a dual-stack IPv6
    socket on the IPv6 wildcard address, and of an IPv4 wildcard socket that reuses the address, over a port that a
    socket uses on 127.0.0.1, and of the dual-stack socket over a port that an IPv4 wildcard socket uses, and the
    ports that it assigns to IPv6 sockets are not free for IPv4.

    On macOS, therefore, a bind of a socket that serves IPv4 clients on all interfaces (an IPv4 socket on 0.0.0.0, or
    a dual-stack IPv6 socket on the IPv6 wildcard address), as a stream or datagram socket:
    - to a given port fails with \c EADDRINUSE if a socket of the type uses the port on 0.0.0.0 or on 127.0.0.1, as
      found by binds of sockets that reuse the address and are closed again: a connection on the port, including one
      in \c TIME_WAIT from an earlier server on the port, does not refuse them, but a listening (or bound datagram)
      socket on the address does.  These binds hold the port for a moment, so a concurrent bind of the port can be
      refused because of them; they are not made for an IPv4 socket that does not reuse the address, which macOS
      itself refuses a port that any socket uses
    - of an IPv6 socket to port 0 gets the port that the system assigns to an IPv4 socket on 0.0.0.0, which no IPv4
      socket uses on any address; a port in use in IPv6 is replaced, up to \c QORE_BIND_RESERVATION_MAX_PORTS times,
      and then the system assigns the port

    A socket bound to a specific address of a port also receives the clients of that address instead of a socket on
    a wildcard address of the port.  Linux refuses a bind with \c SO_REUSEADDR of a specific address to a given port
    if a socket on a wildcard address that covers it holds the port and listens or does not reuse the address; macOS
    allows it.  On macOS, therefore, such a bind fails with \c EADDRINUSE, as found in the system's socket table or,
    where macOS filters the table (for some processes, such as a program that another program started, macOS 27
    lists only the sockets that the process created), in the accessible process descriptors:
    - of a stream socket, if a socket that is not connected holds a wildcard address that covers the address on the
      port, whether it listens or not, because a connection request to a stream socket that is bound but not
      listening is dropped on macOS, while Linux gives it to the socket that listens
    - of a datagram socket, if such a socket does not reuse the address, as on Linux
    .
    unless both sockets reuse the port and belong to the same user, as on Linux.  A bind without \c SO_REUSEADDR is
    refused by macOS itself.

    Where macOS filters the table, every check that finds no holder in the table lists every process ID
    (\c proc_listpids()) and scans the descriptors of every process it can read (\c PROC_PIDLISTFDS and
    \c PROC_PIDFDSOCKETINFO); a process of another user costs a failing call.  The cost grows with the number of
    processes on the system and depends on the host: a bind and listen took about 1 to 2 ms more with about 900 to
    1,400 processes.  Whether the table is filtered is decided once per socket type, by comparing the table with the
    descriptors, each comparison with a full scan.  A comparison that finds a socket of the descriptors missing from
    the table is repeated, because a socket bound, connected or closed between the two snapshots can explain the
    difference, up to QORE_SOCKET_TABLE_MAX_COMPARISONS (3) comparisons in all within one check; when every one of
    them finds a socket missing, the table is taken to omit sockets in that same check.  A comparison that cannot
    tell (it finds no socket of another process, or a snapshot cannot be read) decides nothing; the checks whose
    comparison could not tell are counted per socket type, the count is never reset, and once
    QORE_SOCKET_TABLE_MAX_UNDECIDED (3) of them have been counted, the next check takes the table to omit sockets.
    Once the table is taken to omit sockets, every check scans the descriptors (see
    qore_socket_table_lists_process_sockets()).  Known limits:
    - a socket of another user is not found where the table is filtered, as its descriptors cannot be read
      (\c EPERM); only the rules of macOS itself then apply to it
    - in a process whose table is filtered, while no other process of the user outside the process and its
      descendants holds a bound socket, a socket that the process created but that a process outside its descendants
      now holds (the grandchild of a double fork that \c launchd adopted, or a socket passed with \c SCM_RIGHTS), or
      the reuse of a process ID while the parents of a process are followed, can make the table look complete; the
      checks then use the table alone and do not find the sockets of other processes

    On other systems, and for other binds, it is \c bind().

    @param sock the socket descriptor
    @param addr the address to bind
    @param addrlen the size of the address
    @param socktype the socket type
    @param sandbox_manager the sandbox manager checking binds, if any; an address that it does not allow is not used
    for a check
    @param xsink if given, the scan of the socket table is a cancellation point: when the thread is cancelled or its
    program interrupted, the exception is raised in it, and \c QORE_SOCKET_ERROR is returned with the error number
    \c ECANCELED

    @return 0 for success, \c QORE_SOCKET_ERROR for an error, with the system error number set
*/
DLLLOCAL int qore_socket_bind_unshadowed(int sock, const struct sockaddr* addr, size_t addrlen, int socktype,
    QoreSandboxManager* sandbox_manager, ExceptionSink* xsink = nullptr);

//! Puts a TCP socket in the listening state so that, on macOS, it never shares its port with another listener
/** Two sockets that reuse the address can be bound to overlapping addresses of a port, such as \c 0.0.0.0 and
    \c 127.0.0.1, if neither listens.  Linux then refuses the listen of the second one; macOS allows it, and the socket
    on the more specific address receives the clients of that address.  On macOS, therefore, the listen fails with
    \c EADDRINUSE if another socket that serves an address in common with the socket on its port listens, or does
    not reuse the address, unless both sockets reuse the port and belong to the same user, as on Linux; the system's
    socket table is read for it.

    On other systems, it is \c listen().

    @param sock the socket descriptor
    @param backlog the length of the queue of pending connections
    @param xsink if given, the scan of the socket table is a cancellation point: when the thread is cancelled or its
    program interrupted, the exception is raised in it, and \c QORE_SOCKET_ERROR is returned with the error number
    \c ECANCELED

    @return 0 for success, \c QORE_SOCKET_ERROR for an error, with the system error number set
*/
DLLLOCAL int qore_socket_listen_unshadowed(int sock, int backlog, ExceptionSink* xsink = nullptr);
#if defined(DARWIN) && defined(DEBUG)
//! Debug-only, for the unit tests: the number of scans of the process descriptors that the port checks of macOS have
//! made in the calling thread
DLLLOCAL size_t qore_socket_descriptor_scan_count();
//! Debug-only test scope of the port checks of macOS: the process descriptors are scanned only in this process and
//! its descendants (see qore_socket_port_check_test_scope())
static constexpr int QORE_SOCKET_TEST_OWN_TREE = (1 << 0);
//! Debug-only test scope of the port checks of macOS: the socket table lists only the sockets that this process
//! holds, as macOS 27 lists only the sockets that a process created for a process whose table it filters (see
//! qore_socket_port_check_test_scope())
static constexpr int QORE_SOCKET_TEST_FILTERED_TABLE = (1 << 1);
//! Debug-only, for the unit tests: sets the test scope of the port checks of macOS made in the calling thread
/** @param flags a combination of \c QORE_SOCKET_TEST_OWN_TREE and \c QORE_SOCKET_TEST_FILTERED_TABLE, or 0 for
    none

    @return the previous flags, which a test gives back to this function when it ends
*/
DLLLOCAL int qore_socket_port_check_test_scope(int flags);
//! For the unit tests: how the port checks of macOS find the sockets of a type (\c SOCK_STREAM or \c SOCK_DGRAM)
/** @return 1 if from the system's socket table alone, -1 if from the process descriptors as well, 0 if not decided
    yet
*/
DLLLOCAL int qore_socket_table_check_mode(int socktype);
//! For the unit tests: sets the decision of the port checks of macOS for a socket type and returns the previous one
/** @param socktype \c SOCK_STREAM or \c SOCK_DGRAM
    @param state the state to set, as returned by an earlier call; 0 for a decision that has not been made yet

    @return the previous state, which a test gives back to this function when it ends
*/
DLLLOCAL int qore_socket_table_check_exchange(int socktype, int state);
#endif
DLLLOCAL int sock_get_error();
DLLLOCAL void sock_set_raw_error(int rc);
DLLLOCAL QoreListNode* qore_socket_resolve_addrinfo_asyncio(ExceptionSink* xsink, const char* node,
    const char* service, int family = Q_AF_UNSPEC, int flags = 0, int socktype = Q_SOCK_STREAM,
    int protocol = 0, int timeout_ms = -1);
DLLLOCAL QoreFuture* qore_socket_resolve_addrinfo_asyncio_future(ExceptionSink* xsink, const char* node,
    const char* service, int family = Q_AF_UNSPEC, int flags = 0, int socktype = Q_SOCK_STREAM,
    int protocol = 0, int timeout_ms = -1);
DLLLOCAL QoreFuture* qore_socket_resolve_nameinfo_asyncio_future(ExceptionSink* xsink,
    const struct sockaddr_storage& addr, socklen_t len, int timeout_ms = -1);
DLLLOCAL QoreHashNode* qore_socket_resolve_hostbyaddr_asyncio(ExceptionSink* xsink,
    const struct sockaddr_storage& addr, socklen_t len, int timeout_ms = -1);
DLLLOCAL void qore_socket_error(ExceptionSink* xsink, const char* err, const char* cdesc, const char* mname = nullptr,
    const char* host = nullptr, const char* svc = nullptr, const struct sockaddr *addr = nullptr);
DLLLOCAL void qore_socket_error_intern(int rc, ExceptionSink* xsink, const char* err, const char* cdesc,
    const char* mname = nullptr, const char* host = nullptr, const char* svc = nullptr,
    const struct sockaddr* addr = nullptr);
DLLLOCAL void se_in_op(const char* cname, const char* meth, ExceptionSink* xsink);
DLLLOCAL void se_in_op_thread(const char* cname, const char* meth, ExceptionSink* xsink);
DLLLOCAL void se_not_open(const char* cname, const char* meth, ExceptionSink* xsink, const char* extra = nullptr);
DLLLOCAL void se_timeout(const char* cname, const char* meth, int timeout_ms, ExceptionSink* xsink,
    const char* extra = nullptr);
DLLLOCAL void se_closed(const char* cname, const char* mname, ExceptionSink* xsink);

//! Raises SOCKET-CLOSED for a synchronous call whose operation was canceled before it reached its goal
/** A close of the socket by another thread cancels the operation that waits on the I/O thread; its result has no
    exception, and the call must not return as if it had completed.  Another cancel (of the operation's owner, or the
    controller's stop) ends the call in the same way.

    When the calling thread has a pending cancellation, the cancellation is raised instead (see
    qore_socket_raise_pending_cancel()).

    @param mname the name of the Socket method
    @param xsink for the exception
*/
DLLLOCAL void qore_socket_raise_canceled(const char* mname, ExceptionSink* xsink);

//! Raises the calling thread's pending cancellation, if any, for a synchronous call whose operation ended without
//! reaching its goal (canceled, or ended with an error)
/** A cancellation of the thread can end the operation before the wait for it sees the cancellation: the code that the
    cancellation ends closes the socket (an HTTP client closes its transport), and the close cancels the operation or
    makes it fail; the peer can also reset the connection that it finds closed, so that a write fails (issue #5793).
    The caller must see the cancellation, whichever event ended the operation first, not the error that it caused; an
    error that the operation raised for another reason is replaced as well, as the next cancellation point would raise
    the cancellation in any case.  Also raises a sandbox limit or an interrupt of the thread's Program (see
    qore_check_cancel()).

    @param op the operation, for the exception's description
    @param xsink for the exception

    @return true if an exception was raised
*/
DLLLOCAL bool qore_socket_raise_pending_cancel(const char* op, ExceptionSink* xsink);

class Transform;

#ifdef _Q_WINDOWS
#define GETSOCKOPT_ARG_4 char*
#define SETSOCKOPT_ARG_4 const char*
#define SHUTDOWN_ARG SD_BOTH
#define SHUTDOWN_WR_ARG SD_SEND
#define QORE_INVALID_SOCKET ((int)INVALID_SOCKET)
#define QORE_SOCKET_ERROR SOCKET_ERROR
DLLLOCAL int check_windows_rc(int rc);
DLLLOCAL int windows_set_errno();

#ifndef ECONNRESET
#define ECONNRESET WSAECONNRESET
#endif

#else
// UNIX/Cygwin
#define GETSOCKOPT_ARG_4 void*
#define SETSOCKOPT_ARG_4 void*
#define SHUTDOWN_ARG SHUT_RDWR
#define SHUTDOWN_WR_ARG SHUT_WR
#define QORE_INVALID_SOCKET -1
#define QORE_SOCKET_ERROR -1
#endif

#ifndef _Q_WINDOWS
//! Returns true if the library creates and accepts sockets with \c SOCK_CLOEXEC and \c accept4() where the platform
//! has them; false in a test that takes the path of a system without them (qore_dbg_sock_cloexec_fallback)
DLLLOCAL inline bool qore_sock_cloexec_atomic() {
#ifdef DEBUG
    return !qore_dbg_sock_cloexec_fallback.load(std::memory_order_relaxed);
#else
    return true;
#endif
}
#endif

//! Creates a socket that is close-on-exec without moving it; returns QORE_INVALID_SOCKET on error (errno set)
/** A socket created by the library is never inherited by a program the process starts (with system(), backquote(),
    fork() and exec(), or a module); where the platform supports it (\c SOCK_CLOEXEC), the flag is set atomically, so
    that a fork() in another thread cannot take the socket into a child between its creation and the flag; elsewhere
    (macOS) qore_socket_cloexec_fallback() sets it within the close-on-exec window, which fork() and the library's own
    program starts wait for (qore#8844).  On Windows sockets are not inherited unless
    explicitly requested.
*/
DLLLOCAL inline int qore_socket_cloexec_unmoved(int family, int type, int protocol) {
#ifdef _Q_WINDOWS
    return socket(family, type, protocol);
#else
#ifdef SOCK_CLOEXEC
    if (qore_sock_cloexec_atomic()) {
        int fd = socket(family, type | SOCK_CLOEXEC, protocol);
        if (fd != QORE_INVALID_SOCKET || errno != EINVAL) {
            return fd;
        }
        // a kernel without SOCK_CLOEXEC
    }
#endif
    return qore_socket_cloexec_fallback(family, type, protocol);
#endif
}

//! Creates a socket that is close-on-exec; returns QORE_INVALID_SOCKET on error (errno set)
/** See qore_socket_cloexec_unmoved(); the socket never takes a standard descriptor number
    (qore_move_from_standard_descriptor())
*/
DLLLOCAL inline int qore_socket_cloexec(int family, int type, int protocol) {
    return qore_move_from_standard_descriptor(qore_socket_cloexec_unmoved(family, type, protocol));
}

//! Creates a socket that the library uses for itself, close-on-exec; returns QORE_INVALID_SOCKET on error (errno set)
/** As qore_socket_cloexec(), for a socket that is never given to Qore code (a probe of a port, a socket that holds a
    port for a bind): it never takes a standard descriptor number, whether a sandbox was activated or not
    (qore_move_internal_descriptor(); qore#8540)
*/
DLLLOCAL inline int qore_socket_cloexec_internal(int family, int type, int protocol) {
    return qore_move_internal_descriptor(qore_socket_cloexec_unmoved(family, type, protocol));
}

//! Creates a socket that is close-on-exec and non-blocking; returns QORE_INVALID_SOCKET on error (errno set)
/** The sockets of the library are always non-blocking: every operation on them is a step of a poll operation, which
    handles \c EAGAIN, and the async I/O threads expect it (design/async-socket-io.md, "Sync I/O on Born-Non-Blocking
    Sockets").  Where the platform supports it (\c SOCK_NONBLOCK), the flag is set when the socket is created.
*/
DLLLOCAL inline int qore_socket_cloexec_nonblock(int family, int type, int protocol) {
#if defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
    if (qore_sock_cloexec_atomic()) {
        int fd = socket(family, type | SOCK_CLOEXEC | SOCK_NONBLOCK, protocol);
        if (fd != QORE_INVALID_SOCKET || errno != EINVAL) {
            return qore_move_from_standard_descriptor(fd);
        }
        // a kernel without SOCK_CLOEXEC / SOCK_NONBLOCK
    }
#endif
    int fd2 = qore_socket_cloexec(family, type, protocol);
    if (fd2 == QORE_INVALID_SOCKET) {
        return QORE_INVALID_SOCKET;
    }
#ifdef _Q_WINDOWS
    u_long mode = 1;
    if (ioctlsocket(fd2, FIONBIO, &mode) != 0) {
        closesocket(fd2);
        return QORE_INVALID_SOCKET;
    }
#else
    int flags = fcntl(fd2, F_GETFL, 0);
    if (flags < 0 || fcntl(fd2, F_SETFL, flags | O_NONBLOCK) < 0) {
        int saved_errno = errno;
        ::close(fd2);
        errno = saved_errno;
        return QORE_INVALID_SOCKET;
    }
#endif
    return fd2;
}

//! Accepts a connection on a socket as a close-on-exec socket without moving it; QORE_INVALID_SOCKET on error
/** With \c accept4() where the platform has it; elsewhere (macOS) qore_accept_cloexec_fallback() sets the flag within
    the close-on-exec window (qore#8844); \a fd must then be non-blocking (a blocking one is refused there with
    \c EINVAL)
*/
DLLLOCAL inline int qore_accept_cloexec_unmoved(int fd, struct sockaddr* addr, socklen_t* size) {
#ifdef _Q_WINDOWS
    return ::accept(fd, addr, size);
#else
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    if (qore_sock_cloexec_atomic()) {
        int rc = ::accept4(fd, addr, size, SOCK_CLOEXEC);
        if (rc != QORE_INVALID_SOCKET || errno != ENOSYS) {
            return rc;
        }
    }
#endif
    return qore_accept_cloexec_fallback(fd, addr, size);
#endif
}

//! Accepts a connection on a socket as a close-on-exec socket; returns QORE_INVALID_SOCKET on error (errno set)
DLLLOCAL inline int qore_accept_cloexec(int fd, struct sockaddr* addr, socklen_t* size) {
    return qore_move_from_standard_descriptor(qore_accept_cloexec_unmoved(fd, addr, size));
}

//! Accepts a connection that the library holds for itself as a close-on-exec socket; QORE_INVALID_SOCKET on error
/** As qore_accept_cloexec(), for a connection that is never given to Qore code (the connection that holds a port for
    a bind): it never takes a standard descriptor number, whether a sandbox was activated or not
    (qore_move_internal_descriptor(); qore#8540)
*/
DLLLOCAL inline int qore_accept_cloexec_internal(int fd, struct sockaddr* addr, socklen_t* size) {
    return qore_move_internal_descriptor(qore_accept_cloexec_unmoved(fd, addr, size));
}

//! Accepts a connection as a close-on-exec, non-blocking socket; returns QORE_INVALID_SOCKET on error (errno set)
/** See qore_socket_cloexec_nonblock().  On the platforms without \c accept4(), the BSD systems among them make the
    accepted socket non-blocking when the listening socket is (and the library's listening sockets are); the flag is
    set explicitly otherwise.
*/
DLLLOCAL inline int qore_accept_nonblock(int fd, struct sockaddr* addr, socklen_t* size) {
#if defined(__linux__) && defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
    if (qore_sock_cloexec_atomic()) {
        int rc = ::accept4(fd, addr, size, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (rc != QORE_INVALID_SOCKET || errno != ENOSYS) {
            return qore_move_from_standard_descriptor(rc);
        }
    }
#endif
    int rc2 = qore_accept_cloexec(fd, addr, size);
    if (rc2 == QORE_INVALID_SOCKET) {
        return QORE_INVALID_SOCKET;
    }
#ifdef _Q_WINDOWS
    u_long mode = 1;
    if (ioctlsocket(rc2, FIONBIO, &mode) != 0) {
        closesocket(rc2);
        return QORE_INVALID_SOCKET;
    }
#else
    int flags = fcntl(rc2, F_GETFL, 0);
    if (flags < 0 || (!(flags & O_NONBLOCK) && fcntl(rc2, F_SETFL, flags | O_NONBLOCK) < 0)) {
        int saved_errno = errno;
        ::close(rc2);
        errno = saved_errno;
        return QORE_INVALID_SOCKET;
    }
#endif
    return rc2;
}

//! Creates a socket and immediately sets it to non-blocking mode.
/** Returns the socket descriptor, or QORE_INVALID_SOCKET on error (errno set); see qore_socket_cloexec_nonblock()
*/
DLLLOCAL inline int create_nonblocking_socket(int family, int type, int protocol) {
    return qore_socket_cloexec_nonblock(family, type, protocol);
}

template <typename T>
class PrivateDataListHolder {
public:
    DLLLOCAL PrivateDataListHolder(ExceptionSink* xsink) : xsink(xsink) {
    }

    DLLLOCAL ~PrivateDataListHolder() {
        for (auto& i : pd_vec)
            i->deref(xsink);
    }

    DLLLOCAL T* add(const QoreObject* o, qore_classid_t cid) {
        T* pd = static_cast<T*>(o->getReferencedPrivateData(cid, xsink));
        if (!pd)
            return nullptr;
        pd_vec.push_back(pd);
        return pd;
    }

private:
    typedef std::vector<T*> pd_vec_t;
    pd_vec_t pd_vec;
    ExceptionSink* xsink;
};

struct qore_socketsource_private {
    QoreStringNode* address;
    QoreStringNode* hostname;

    DLLLOCAL qore_socketsource_private() : address(0), hostname(0) {
    }

    DLLLOCAL ~qore_socketsource_private() {
        if (address)  address->deref();
        if (hostname) hostname->deref();
    }

    DLLLOCAL void setAddress(QoreStringNode* addr) {
        assert(!address);
        address = addr;
    }

    DLLLOCAL void setAddress(const char* addr) {
        assert(!address);
        address = new QoreStringNode(addr);
    }

    DLLLOCAL void setHostName(const char* host) {
        assert(!hostname);
        hostname = new QoreStringNode(host);
    }

    DLLLOCAL void setAll(QoreObject* o, ExceptionSink* xsink) {
        if (address) {
            o->setValue("source", address, xsink);
            address = 0;
        }

        if (hostname) {
            o->setValue("source_host", hostname, xsink);
            hostname = 0;
        }
    }
};

//! Returns true if the calling thread is an async I/O controller thread
/** Used by OptionalNonBlockingHelper to skip unnecessary fd flag toggling
    on the I/O thread where sockets are already non-blocking.
*/
DLLLOCAL bool qore_on_async_io_thread();

//! Returns the key that the operations of the socket are registered under with the async I/O controller
DLLLOCAL std::string qore_socket_async_io_route_key(const qore_socket_private* priv);

//! Returns true if the calling thread is executing a Qore continuePoll() callback for async I/O
DLLLOCAL bool qore_in_async_io_continue_poll_worker();

#ifdef DEBUG
//! Overrides the async I/O thread flag for focused unit tests
/** @return the previous async I/O thread flag value
*/
DLLLOCAL bool qore_set_async_io_thread_for_test(bool value);
#endif

//! Makes the socket non-blocking for an I/O call, if it is not already; the socket stays non-blocking
/** A check of the socket's known state, without a system call, for the sockets of the library, which are non-blocking
    from their creation; see qore_socket_private::fd_nonblocking
*/
class OptionalNonBlockingHelper {
public:
    DLLLOCAL OptionalNonBlockingHelper(qore_socket_private& s, bool n_set, ExceptionSink* xs);
};

class PrivateQoreSocketTimeoutBase {
public:
    // Monotonic clock for the elapsed-time measurement (timeout warning and throughput
    // accounting): a realtime clock jump between this capture and the post-op read in
    // the helpers' destructors / finalize() would otherwise skew dt and mis-fire the
    // socket timeout/throughput warning callbacks.  Matches ConnectionPool and
    // DatasourcePool.
    DLLLOCAL PrivateQoreSocketTimeoutBase(qore_socket_private* s) : sock(s), start(sock ? q_get_monotonic_us() : 0) {
    }

protected:
    struct qore_socket_private* sock;
    int64 start;
};

class PrivateQoreSocketTimeoutHelper : public PrivateQoreSocketTimeoutBase {
public:
    DLLLOCAL PrivateQoreSocketTimeoutHelper(qore_socket_private* s, const char* op);
    DLLLOCAL ~PrivateQoreSocketTimeoutHelper();

protected:
    const char* op;
};

class PrivateQoreSocketThroughputHelper : public PrivateQoreSocketTimeoutBase {
public:
    DLLLOCAL PrivateQoreSocketThroughputHelper(qore_socket_private* s, bool snd);
    DLLLOCAL ~PrivateQoreSocketThroughputHelper();

    DLLLOCAL void finalize(int64 bytes);

protected:
    bool send;
};

struct qore_socket_private;

struct qore_socket_op_helper {
protected:
    qore_socket_private* s;

public:
    DLLLOCAL qore_socket_op_helper(qore_socket_private* sock);
    DLLLOCAL ~qore_socket_op_helper();
};

//! Creates the TLS connection of a socket and releases it again if setting it up fails
/** Holds a reference of its own to the connection, so the connection can be set up with get() while another thread
    closes the socket.
*/
class SSLSocketHelperHelper {
protected:
    qore_socket_private* s;
    SSLSocketHelper* ssl;
    bool context_saved = false;

public:
    DLLLOCAL SSLSocketHelperHelper(qore_socket_private* sock, bool set_thread_context = false);

    DLLLOCAL ~SSLSocketHelperHelper();

    //! Returns the new connection
    DLLLOCAL SSLSocketHelper* get() const {
        return ssl;
    }

    //! Releases the socket's reference to the new connection, unless a thread closing the socket released it
    DLLLOCAL void error();
};

constexpr int SCIPS_CONNECT = 0;
constexpr int SCIPS_CHECK_CONNECT = 1;

//! Happy Eyeballs (RFC 8305) Connection Attempt Delay in milliseconds
constexpr int HAPPY_EYEBALLS_DELAY_MS = 250;

//! Happy Eyeballs states
constexpr int HEBS_FIRST_CONNECT = 0;
constexpr int HEBS_RACING = 1;
constexpr int HEBS_CONNECTED = 2;
constexpr int HEBS_RESOLVING = 3;

//! A socket descriptor shared by the users that keep it open: I/O calls, event loop registrations and its owner
/** The last reference closes the descriptor if @ref close_on_release is set.  A socket uses it for its own descriptor
    (see qore_socket_private::shared_fd); other owners make one with qore_owned_descriptor_create().
*/
struct QoreSharedDescriptor {
    //! the descriptor
    int fd;
    //! set when the descriptor is given up while it is used: the last reference closes it
    bool close_on_release = false;
    //! set while the connection attempt that the socket adopted the descriptor from holds it (qore#6962)
    /** Set and cleared with the socket's @ref qore_socket_private::close_m held: a close of the socket then makes the
        descriptor inert instead of leaving the connection open until the attempt releases it (see
        qore_socket_private::releaseAttemptHold())
    */
    bool attempt_hold = false;
    //! the wakes of the async I/O registrations of the descriptor (see qore_descriptor_hold_set_close_wake())
    /** Changed and read with the socket's @ref qore_socket_private::close_m held: a close of the socket that gives
        the descriptor up while it is held runs them after the lock is released, as the event loop is not told of a
        close that makes the descriptor inert (qore#7003)
    */
    std::vector<std::shared_ptr<std::function<void()>>> close_wakes;

    //! the fork generation of the process that made the object (see qore_fork_get_generation())
    /** The uses that the threads of a parent process had of the descriptor when it called fork() are never released
        in the child, so an object with another generation does not tell whether the child uses the descriptor
    */
    const unsigned fork_generation = qore_fork_get_generation();

    DLLLOCAL explicit QoreSharedDescriptor(int fd) : fd(fd) {
    }

    DLLLOCAL ~QoreSharedDescriptor();

    QoreSharedDescriptor(const QoreSharedDescriptor&) = delete;
    QoreSharedDescriptor& operator=(const QoreSharedDescriptor&) = delete;
};

//! Sets the function that a close of the socket runs when it gives up the descriptor of a hold (qore#7003)
/** @param hold a hold that a pollable object's holdPollableDescriptor() returned
    @param wake run once the socket's close lock is released, by the thread that closes the socket, while the hold
    exists: a close that makes the descriptor inert gives the event loop no event for the registration

    @return true if the hold is a socket's descriptor hold, which then has the function, false if not
*/
DLLLOCAL bool qore_descriptor_hold_set_close_wake(const std::shared_ptr<void>& hold, std::function<void()> wake);

#ifdef DEBUG
//! Debug builds: if set, called by the thread that closes a socket right before it runs the wakes of the
//! registrations of a descriptor that it gave up while it was held (see qore_descriptor_hold_set_close_wake())
/** For the C++ unit tests of a close of a registered connection (qore#7003)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_before_close_wakes;
//! Debug builds: if set, called with the socket by the thread that closes it right after prepareForClose() shut the
//! descriptor down, without the socket's close lock, before the close gives the descriptor up
/** For the C++ unit tests of a connection step between the shutdown of a close and the close
*/
DLLLOCAL extern std::atomic<void (*)(qore_socket_private*)> qore_dbg_after_pre_close_shutdown;
#endif

#ifdef DEBUG
//! Debug builds: if true, no inert socket can be made for a descriptor that a connection attempt holds when the socket
//! is closed (see qore_socket_private::makeInertLocked()), as when the process has no free descriptor
DLLLOCAL extern std::atomic<bool> qore_dbg_inert_socket_fails;
//! Debug builds: if true, the inert socket cannot take the number of a descriptor held by a connection attempt when
//! the socket is closed (a failed dup2() or dup3(); see qore_socket_private::makeInertLocked())
DLLLOCAL extern std::atomic<bool> qore_dbg_inert_dup_fails;
//! Debug builds: the number of closes of a descriptor held by a connection attempt that could not make it inert
DLLLOCAL extern std::atomic<unsigned> qore_dbg_inert_socket_fallbacks;
#endif

//! Makes an owned descriptor: a descriptor that its owner can give up while an async I/O thread has it registered
/** The descriptors that an operation gives the async I/O controller as extra fds of its poll info, such as the
    connection attempts of happy eyeballs or the sockets of a c-ares channel, are registered by number, and their owner
    closes them when it is done with them, also while an I/O thread still has them registered: the number could then be
    given to another object first.  The owner makes such a descriptor with this function and gives it up with
    qore_owned_descriptor_release(); an I/O thread that registers the number takes a hold of it
    (qore_owned_descriptor_hold()), and the descriptor is closed when its owner and every hold have released it.

    @param fd the descriptor, which the returned object owns from now on
    @return the owned descriptor; the caller holds the owner's reference
*/
DLLLOCAL std::shared_ptr<QoreSharedDescriptor> qore_owned_descriptor_create(int fd);

//! Gives up an owned descriptor: it is closed now, or when the last hold of it is released
/** @param fd the owner's reference, which is reset; nothing happens if it is null
*/
DLLLOCAL void qore_owned_descriptor_release(std::shared_ptr<QoreSharedDescriptor>& fd);

//! Takes a hold of the owned descriptor with the given number, if any, which keeps it open while the hold exists
/** @return the hold, or a null pointer if no owner has an owned descriptor with this number
*/
DLLLOCAL std::shared_ptr<void> qore_owned_descriptor_hold(int fd);

//! Hands an owned descriptor over to a socket, which closes it itself from now on
/** No new hold can be taken of the descriptor afterwards; the holds that exist count as uses of the socket's
    descriptor (see qore_socket_private::shared_fd).

    @param fd the owned descriptor, which is reset
    @return the descriptor for the socket's @ref qore_socket_private::shared_fd
*/
DLLLOCAL std::shared_ptr<QoreSharedDescriptor> qore_owned_descriptor_adopt(std::shared_ptr<QoreSharedDescriptor>& fd);

#if ARES_VERSION >= 0x012200
//! The sockets of a c-ares channel, as owned descriptors (see qore_owned_descriptor_create())
/** c-ares closes a socket of its channel when it is done with it, while an async I/O thread can still have it
    registered as an extra fd of the resolving operation; with these socket functions, the socket is then closed when
    the I/O thread has removed it.  The object must outlive the channel, as c-ares closes the channel's sockets when it
    destroys it.
*/
class QoreCaresSockets {
public:
    DLLLOCAL QoreCaresSockets() = default;
    DLLLOCAL ~QoreCaresSockets();

    //! Makes the channel use these socket functions; returns an ARES_* status
    DLLLOCAL int install(ares_channel_t* channel);

#ifdef DEBUG
    //! Makes each UDP socket of the channel one end of a socketpair whose other end is given to @p peer (see
    //! qore_dbg_cares_set_local_transport()); called before the channel makes a socket
    DLLLOCAL void setDbgLocalTransport(void (*peer)(int fd, void* arg), void* arg) {
        dbg_local_peer = peer;
        dbg_local_peer_arg = arg;
    }
#endif

    QoreCaresSockets(const QoreCaresSockets&) = delete;
    QoreCaresSockets& operator=(const QoreCaresSockets&) = delete;

private:
    std::mutex lock;
    //! the open sockets of the channel, by descriptor
    std::unordered_map<int, std::shared_ptr<QoreSharedDescriptor>> fds;
#ifdef DEBUG
    //! called with the other end of each UDP socketpair (see setDbgLocalTransport())
    void (*dbg_local_peer)(int fd, void* arg) = nullptr;
    //! the argument of @ref dbg_local_peer
    void* dbg_local_peer_arg = nullptr;
    //! the address that c-ares connected each socketpair socket to, by descriptor (empty before it is connected)
    std::unordered_map<int, std::pair<struct sockaddr_storage, socklen_t>> dbg_local_addrs;

    //! Returns true and the address that a socketpair socket was connected to, or false if @p sock is not one
    DLLLOCAL bool getDbgLocalAddr(int sock, struct sockaddr_storage& addr, socklen_t& len);
    //! Forgets a socketpair socket that is closed before c-ares gets it
    DLLLOCAL void dbgForgetLocal(int sock);
#endif

    DLLLOCAL static ares_socket_t asocket(int domain, int type, int protocol, void* user_data);
    DLLLOCAL static int aclose(ares_socket_t sock, void* user_data);
    DLLLOCAL static int asetsockopt(ares_socket_t sock, ares_socket_opt_t opt, const void* val,
            ares_socklen_t val_size, void* user_data);
    DLLLOCAL static int aconnect(ares_socket_t sock, const struct sockaddr* address, ares_socklen_t address_len,
            unsigned int flags, void* user_data);
    DLLLOCAL static ares_ssize_t arecvfrom(ares_socket_t sock, void* buffer, size_t length, int flags,
            struct sockaddr* address, ares_socklen_t* address_len, void* user_data);
    DLLLOCAL static ares_ssize_t asendto(ares_socket_t sock, const void* buffer, size_t length, int flags,
            const struct sockaddr* address, ares_socklen_t address_len, void* user_data);
    DLLLOCAL static int agetsockname(ares_socket_t sock, struct sockaddr* address, ares_socklen_t* address_len,
            void* user_data);
    DLLLOCAL static int abind(ares_socket_t sock, unsigned int flags, const struct sockaddr* address,
            socklen_t address_len, void* user_data);
    DLLLOCAL static unsigned int aif_nametoindex(const char* ifname, void* user_data);
    DLLLOCAL static const char* aif_indextoname(unsigned int ifindex, char* ifname_buf, size_t ifname_buf_len,
            void* user_data);

    friend class QoreCaresSocketsTest;
};
#endif

struct SocketResolvedAddrInfo {
    int family = AF_UNSPEC;
    int socktype = SOCK_STREAM;
    int protocol = 0;
    socklen_t addrlen = 0;
    struct sockaddr_storage addr = {};
    std::string canonname;
};

//! An address that the hosts file gives a name
struct QoreHostsFileAddress {
    int family = AF_UNSPEC;
    //! the IPv4 (the first 4 bytes) or IPv6 address
    unsigned char addr[16] = {};
};

//! Returns the name of a c-ares status as given in the \c status key of a name lookup error's argument
/** For example \c "ENOTFOUND" for \c ARES_ENOTFOUND; \c "EUNKNOWN" for a status that has no name here
*/
DLLLOCAL const char* qore_cares_status_name(int status);

//! Returns the argument of a name lookup error that failed with the given c-ares status: <tt>{"status": name}</tt>
/** See qore_cares_status_name(); the caller owns the reference
*/
DLLLOCAL QoreHashNode* qore_cares_error_arg(int status);

//! Returns true if a c-ares status is a definite answer about a name: \c ENOTFOUND or \c ENODATA
/** These are the answers that can differ by address family; see QoreCaresAddrInfoResolver::complete()
*/
DLLLOCAL bool qore_cares_status_is_definite(int status);

class QoreCaresAddrInfoResolver {
public:
    DLLLOCAL QoreCaresAddrInfoResolver(std::string host, std::string service, int family, int type, int protocol,
            int flags = 0);

    DLLLOCAL QoreCaresAddrInfoResolver(const char* host, const char* service, int family, int type, int protocol,
            int flags = 0);

    DLLLOCAL ~QoreCaresAddrInfoResolver();

    //! Returns 0 when done, 1 when polling must continue, -1 on initialization or resolver error
    DLLLOCAL int continuePoll(ExceptionSink* xsink);

    DLLLOCAL const std::vector<SocketResolvedAddrInfo>& getAddresses() const {
        return addrs;
    }

    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& fds) const;
    DLLLOCAL int getPollTimeoutMs() const;

private:
    friend class QoreCaresCheckTest;

    DLLLOCAL int start(ExceptionSink* xsink);
    //! Answers a numeric address without creating a c-ares channel; returns false if c-ares must resolve the host
    /** An IPv4 or IPv6 address literal with a numeric port (or none) needs no lookup, and creating a channel reads
        the system's resolver configuration files.  The answer is the one c-ares gives: a single address of the
        literal's family with the requested socket type and protocol.

        @return true if the lookup is done
    */
    DLLLOCAL bool startNumeric();
    //! Destroys the channel and starts the lookup again on a new one after c-ares lost its query
    DLLLOCAL int restart(ExceptionSink* xsink);
    DLLLOCAL void process(ExceptionSink* xsink);
    DLLLOCAL void updateFd(ares_socket_t socket_fd, int readable, int writable);
    //! Records the result of the lookup
    /** A definite failure (see qore_cares_status_is_definite()) of a lookup during which a query failed (a SERVFAIL,
        NOTIMP or REFUSED answer, a timeout or a connection error; see serverStateCallback()) is checked (see
        Check):
        - a lookup of both address families (\c AF_UNSPEC) is confirmed by a lookup of each family: c-ares gives the
          status of the family whose query finished last, which hid a failure of the other family that might not
          happen again
        - a lookup of a single-label name, which c-ares looks up with the search domains, asks for the name itself
          (see startProbe()): c-ares goes on to the next name after a SERVFAIL or REFUSED answer for a single-label
          name (c-ares issue #852, for systemd-resolved, which refuses or fails single-label names by policy), so a
          later definite answer for a search domain hid it; a single-label name that such a server fails or refuses
          by policy then fails with that status, which is not a definite answer about the name

        A lookup during which no query failed is definite as c-ares gives it, with no other query.
    */
    DLLLOCAL void complete(int new_status, struct ares_addrinfo* res);
    //! Decides what follows a definite failure or a finished check, after c-ares has returned
    /** c-ares 1.34.9 reports the failed queries (serverStateCallback()) when its public call returns, after the
        callbacks of the lookups, and a check takes the environment lock that the start of a lookup holds, so neither
        is done in a callback
    */
    DLLLOCAL void advance();
    //! Starts the check that pending_check names
    DLLLOCAL void startCheck();
    //! Starts the lookup of each address family that confirms the definite failure of a lookup of both
    DLLLOCAL void startConfirmation();
    //! Starts the queries for a single-label name itself, without the search domains
    DLLLOCAL void startProbe();
    //! Starts the lookup again once, after a check found that the name has addresses after all
    /** The addresses are those of a lookup, in the order that c-ares gives them (RFC 6724), not those of the checks;
        if it fails with a definite status after the check saw a temporary failure, it fails with that failure (see
        repeat_failure); a definite failure during which one of its own queries failed is checked again, and if that
        check finds an address again, the lookup fails with the check's temporary status, or ESERVFAIL
    */
    DLLLOCAL void startRepeat();
    //! Records the result of a lookup or query of a check
    /** @param new_status the status of the lookup or query
        @param found true if it found an address or a record
    */
    DLLLOCAL void checked(int new_status, bool found);
    //! Ends a check whose lookups and queries have all finished
    DLLLOCAL void finishCheck();
    //! Adds the addresses of a c-ares result
    DLLLOCAL void addAddresses(const struct ares_addrinfo* res);
    //! Drops the check of a failure
    DLLLOCAL void resetCheck() noexcept;
    //! Returns true if the host is a single label, which c-ares looks up with the search domains
    DLLLOCAL bool singleLabel() const;
    //! Removes the loopback addresses that c-ares added to the hosts file's answer for a localhost name
    DLLLOCAL void keepHostsFileAddresses() noexcept;
    DLLLOCAL int raiseError(ExceptionSink* xsink) const;

    DLLLOCAL static void callback(void* arg, int status, int, struct ares_addrinfo* res);
    DLLLOCAL static void confirmCallback(void* arg, int status, int, struct ares_addrinfo* res);
    DLLLOCAL static void probeCallback(void* arg, ares_status_t status, size_t timeouts,
            const ares_dns_record_t* dnsrec);
    //! Counts the queries that failed; see complete()
    DLLLOCAL static void serverStateCallback(const char* server, ares_bool_t success, int flags, void* data);
    DLLLOCAL static void sockStateCallback(void* arg, ares_socket_t socket_fd, int readable, int writable);

    std::string host;
    std::string service;
    bool has_host = false;
    bool has_service = false;
    int family;
    int type;
    int protocol;
    int flags;
    ares_channel_t* channel = nullptr;
    struct ares_addrinfo* result = nullptr;
    std::vector<SocketResolvedAddrInfo> addrs;
    //! the addresses that the hosts file gives a localhost name (RFC 6761), if it has the name
    std::vector<QoreHostsFileAddress> hosts_file_addrs;
    //! true if the name looked up is a localhost name (RFC 6761 section 6.3; see keepHostsFileAddresses())
    bool hosts_file_localhost = false;
    std::unordered_map<int, int> fd_events;
    int status = ARES_SUCCESS;
    //! the hints of the lookup
    struct ares_addrinfo_hints hints = {};
    //! The checks of a definite failure; see complete()
    enum class Check {
        None,
        //! a lookup of each address family
        Confirm,
        //! the queries for a single-label name itself
        Probe,
        //! the lookup again, as a check found an address
        Repeat,
    };
    //! the check to start after c-ares has returned
    Check pending_check = Check::None;
    //! the last check started
    Check running_check = Check::None;
    //! set when the lookup failed with a definite status, which advance() decides on
    bool lookup_definite = false;
    //! set when the lookups or queries of the running check have finished, which advance() decides on
    bool check_finished = false;
    //! the lookups or queries of the running check that have not finished
    int check_remaining = 0;
    //! the status of a checked failure: definite unless a lookup or query of the check fails otherwise
    int check_status = ARES_SUCCESS;
    //! set if a lookup or query of the check found an address or a record
    bool check_found = false;
    //! the queries that failed on the channel (see serverStateCallback())
    unsigned server_failures = 0;
    //! the queries that had failed when the running check started
    unsigned check_failures_start = 0;
    //! set when the lookup was started again (see startRepeat()), whose result is not checked again
    bool repeated = false;
    //! the temporary failure that the check before the lookup was started again saw, or ARES_SUCCESS
    int repeat_failure = ARES_SUCCESS;
    //! the number of times the lookup was started again after c-ares lost its query
    unsigned lost_query_restarts = 0;
    bool started = false;
    bool done = false;
    //! set while the channel is destroyed for a restart, whose ARES_EDESTRUCTION result is not the lookup's
    bool restarting = false;
#if ARES_VERSION >= 0x012200
    //! the channel's sockets; destroyed after the channel (see ~QoreCaresAddrInfoResolver())
    QoreCaresSockets sockets;
#endif
};

class QoreCaresNameInfoResolver {
public:
    DLLLOCAL QoreCaresNameInfoResolver(const struct sockaddr_storage& addr, socklen_t len, int flags = 0);
    DLLLOCAL ~QoreCaresNameInfoResolver();

    //! Returns 0 when done, 1 when polling must continue, -1 on initialization error
    DLLLOCAL int continuePoll(ExceptionSink* xsink);

    DLLLOCAL const std::string& getHostname() const {
        return hostname;
    }

    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& fds) const;
    DLLLOCAL int getPollTimeoutMs() const;

private:
    DLLLOCAL int start(ExceptionSink* xsink);
    //! Destroys the channel and starts the lookup again on a new one after c-ares lost its query
    DLLLOCAL int restart(ExceptionSink* xsink);
    DLLLOCAL void process();
    DLLLOCAL void updateFd(ares_socket_t socket_fd, int readable, int writable);
    DLLLOCAL void complete(int new_status, char* node);

    DLLLOCAL static void callback(void* arg, int status, int, char* node, char*);
    DLLLOCAL static void sockStateCallback(void* arg, ares_socket_t socket_fd, int readable, int writable);

    struct sockaddr_storage addr = {};
    socklen_t len = 0;
    int flags = 0;
    ares_channel_t* channel = nullptr;
    std::unordered_map<int, int> fd_events;
    std::string hostname;
    int status = ARES_SUCCESS;
    //! the number of times the lookup was started again after c-ares lost its query
    unsigned lost_query_restarts = 0;
    bool started = false;
    bool done = false;
    //! set while the channel is destroyed for a restart, whose ARES_EDESTRUCTION result is not the lookup's
    bool restarting = false;
#if ARES_VERSION >= 0x012200
    //! the channel's sockets; destroyed after the channel (see ~QoreCaresNameInfoResolver())
    QoreCaresSockets sockets;
#endif
};

//! Happy Eyeballs (RFC 8305) connection racing poll state for async I/O
/** Races IPv6 and IPv4 connections with a 250ms stagger.  Manages multiple
    raw file descriptors independently of qore_socket_private; assigns the
    winning fd only after the race concludes.
*/
class SocketConnectInetHappyEyeballsPollState : public AbstractPollState {
public:
    DLLLOCAL SocketConnectInetHappyEyeballsPollState(ExceptionSink* xsink, qore_socket_private* sock, const char* host,
            const char* service, int family = AF_UNSPEC, int type = SOCK_STREAM, int protocol = 0,
            QoreSandboxManager* sandbox_manager = nullptr);

    DLLLOCAL ~SocketConnectInetHappyEyeballsPollState();

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink) override;

    //! Returns extra fds that need to be polled for write readiness (connect completion)
    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& fds) const;

    //! Returns the descriptors of getExtraFds() for the public API: the resolver's, then the other attempts'
    /** A module's operation that makes the connection with QoreSocket::startConnect() waits only for what the public
        API reports; while the host name is resolved the socket has no descriptor, and the resolver's descriptors are
        the only ones that continue the connection
    */
    DLLLOCAL virtual std::vector<ExtraWaitFd> getExtraWaitFds() override;

    //! Returns the operation-specific poll timeout, or -1 when no timeout is needed
    /** The resolver's timer while the host name is resolved, the RFC 8305 connection attempt delay while an address
        waits for its attempt
    */
    DLLLOCAL virtual int getPollTimeoutMs() const override;

    //! Returns the primary socket events to poll for the current state
    DLLLOCAL int getPrimaryPollEvents(int rc) const;

    //! Returns true if the set of connect fds changed since the last call, and clears the flag
    /** The owning poll operation must bump its fd generation when this returns true so the
        async I/O controller re-registers the primary fd; the primary fd changes when the
        first racing attempt fails and another active attempt takes its place.

        @since %Qore 3.0
    */
    DLLLOCAL bool takeFdSetChanged() {
        bool rv = fd_set_changed;
        fd_set_changed = false;
        return rv;
    }

    //! Returns true if another address is still waiting for a connect attempt
    DLLLOCAL bool hasPendingAddresses() const {
        return next_addr_idx < sorted_addrs.size();
    }

    //! Returns the Happy Eyeballs state
    DLLLOCAL int getState() const {
        return he_state;
    }

private:
    struct ConnAttempt {
        int fd = QORE_INVALID_SOCKET;
        size_t addr_idx = 0;
        //! the attempt's descriptor while the attempt owns it; null once the socket has taken it over
        /** An attempt that is not the socket's descriptor is an extra fd of the operation: an async I/O thread can
            hold it (see qore_owned_descriptor_create())
        */
        std::shared_ptr<QoreSharedDescriptor> owned;
        //! the attempt's hold of its descriptor once the socket has taken it over (qore#6962); null otherwise
        /** Taken with the socket's @ref qore_socket_private::close_m held when the socket adopts the descriptor
            (qore_socket_private::setDescriptor(), qore_socket_private::replaceDescriptor()).  The attempt keeps the
            number to check the connection; a close of the socket (a connect timeout, or a close by its owner) while
            the attempt has the hold leaves the descriptor open and marks it to be closed by its last reference, so
            the number cannot be given to another descriptor while the attempt can still use it.  The attempt never
            closes such a descriptor itself, nor polls it as an extra fd: it gives it up by releasing the hold.
        */
        std::shared_ptr<QoreSharedDescriptor> sock_hold;

        DLLLOCAL ConnAttempt() = default;
        DLLLOCAL ConnAttempt(ConnAttempt&&) = default;
        DLLLOCAL ConnAttempt& operator=(ConnAttempt&&) = delete;
        ConnAttempt(const ConnAttempt&) = delete;
        ConnAttempt& operator=(const ConnAttempt&) = delete;

        //! Gives the attempt's descriptor up if the attempt still owns it
        DLLLOCAL ~ConnAttempt() {
            qore_owned_descriptor_release(owned);
        }
    };

    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    qore_socket_private* sock;
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;
    std::string host, service;
    //! The destination that this connection to a proxy is made for, checked against the sandbox first
    std::string via_host, via_service;
    //! Where the connection leads; published on the socket when the connection is made
    std::shared_ptr<QoreConnectionDestinations> destinations;
    std::vector<SocketResolvedAddrInfo> addrs;
    std::vector<size_t> sorted_addrs;
    std::vector<ConnAttempt> active_attempts;
    size_t next_addr_idx = 0;
    int family = AF_UNSPEC;
    int type = SOCK_STREAM;
    int protocol = 0;
    int prt = -1;
    int he_state = HEBS_RESOLVING;
    int winning_idx = -1;
    bool multi_family = false;
    //! Set whenever an attempt fd is created or closed, or the primary fd is reassigned
    bool fd_set_changed = false;
    //! The error of the last connection attempt that failed (sock_get_raw_error()), reported when all have failed
    /** Kept here and not left in errno: an attempt that fails is given up, and the other attempts are checked, before
        the error is raised, all with system calls of their own
    */
    int last_error = 0;
    //! The @ref qore_socket_private::fd_generation "generation" of the socket's descriptor since this operation last
    //! gave it one (or since the operation started): a close of the socket, or a descriptor that another caller gave
    //! it, changes it, and the operation then gives the socket no descriptor (qore#7003)
    uint32_t sock_gen = 0;

    //! Continue asynchronous DNS resolution
    /** Returns 0 when resolved, 1 when polling must continue, -1 on error */
    DLLLOCAL int continueResolve(ExceptionSink* xsink);

    //! Resolves the destination of a proxy connection and checks every address against the sandbox
    /** Returns 0 when the destination is allowed, 1 when polling must continue, -1 on error */
    DLLLOCAL int continueProxyTargetCheck(ExceptionSink* xsink);

    //! Handles resolver completion and initializes Happy Eyeballs address ordering
    DLLLOCAL int finishResolve(ExceptionSink* xsink);

    //! Raises the error of the last connection attempt that failed
    DLLLOCAL void raiseConnectError(ExceptionSink* xsink) const;

    //! Start a non-blocking connect to the next address in sorted_addrs
    /** Returns 0 on immediate connect, 1 on EINPROGRESS, -1 on error */
    DLLLOCAL int startNextConnect(ExceptionSink* xsink);

    //! Check if a specific attempt has completed
    /** Returns 0 = connected, 1 = still in progress, -1 = failed */
    DLLLOCAL int checkAttempt(size_t idx);

    //! Close all fds except the winner and assign winner to sock
    DLLLOCAL void assignWinner(ExceptionSink* xsink);

    //! Close all active fds (cleanup)
    DLLLOCAL void closeAllFds();

    //! Gives up the attempt descriptor \a fd, which is the socket's descriptor, for that of \a next (another active
    //! attempt, whose owned descriptor the socket takes over), or for none if \a next is null
    /** An async I/O thread can have the socket's descriptor registered in its event loop and hold it open (see
        qore_socket_private::DescriptorHold): the descriptor is then closed when the I/O thread has removed it, so its
        number cannot be given to another object before; otherwise it is closed now.  If a concurrent close of the
        socket has released the descriptor already, nothing is closed here.

        @return true if the socket gave the descriptor up, false if it was closed, or given another descriptor, since
        this operation last gave it one
    */
    DLLLOCAL bool releasePrimaryFd(int fd, ConnAttempt* next);

    //! Raises the connection's error, or the close's if the socket was closed since this operation last gave it a
    //! descriptor (whose effect, such as a shutdown's error, can be what made the attempts fail)
    DLLLOCAL void raiseConnectErrorOrClosed(ExceptionSink* xsink);

    //! Returns true if the socket was closed, or given another descriptor, since this operation last gave it one
    /** Read with the socket's close lock held, where a close changes the generation (see @ref sock_gen)
    */
    DLLLOCAL bool socketChanged() const;
};

#ifndef _Q_WINDOWS
//! A UNIX socket path that the sandbox file-system policy checked, pinned against a concurrent change (qore#7518)
/** The operation reaches the socket file through what was pinned: on Linux, through the procfs link of the descriptor
    held (the directory for a bind, the socket file itself for a connection); where the system can bind and connect
    relative to a directory (FreeBSD), relative to the directory held; on macOS, through the canonical path checked
    (the socket file is removed on close through the directory held)
*/
struct QoreUnixSocketPin {
    //! the descriptor held: the directory of the socket file (bind; connection with \c at), or the socket file
    int fd = -1;
    //! the canonical path of the socket file that the policy checked
    std::string canon;
    //! true if the address is relative to the directory held (bindat(), connectat())
    bool at = false;
    //! true if the address is relative to the directory held through the working directory of the thread (macOS:
    //! pthread_fchdir_np())
    bool thread_cwd = false;
    //! the function that sets the working directory of the thread, decided when the path was pinned (macOS)
    int (*fchdir_np)(int) = nullptr;
    //! the name of the socket file in the directory held (bind)
    std::string leaf;

    DLLLOCAL QoreUnixSocketPin() = default;
    DLLLOCAL QoreUnixSocketPin(const QoreUnixSocketPin&) = delete;
    DLLLOCAL QoreUnixSocketPin& operator=(const QoreUnixSocketPin&) = delete;

    DLLLOCAL ~QoreUnixSocketPin() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
};

#ifdef __APPLE__
//! Returns the private macOS function that sets the working directory of the calling thread (pthread_fchdir_np()),
//! resolved at run time, or nullptr if it is not available (qore#7518)
DLLLOCAL int (*qore_pthread_fchdir_np())(int);

//! Sets the working directory of the calling thread to a directory for the life of the object, and restores the
//! process working directory for the thread when it is destroyed (macOS; qore#7518)
/** The thread then uses the working directory of the process: a working directory of its own that an application
    that embeds the library set for the thread is not kept (Qore sets none)
*/
class QoreThreadCwdHelper {
public:
    DLLLOCAL QoreThreadCwdHelper(int (*fchdir_np)(int), int dirfd) : fchdir_np(fchdir_np) {
        set = fchdir_np && !fchdir_np(dirfd);
        if (!fchdir_np) {
            errno = ENOSYS;
        }
    }

    DLLLOCAL ~QoreThreadCwdHelper() {
        if (set) {
            int err = errno;
            fchdir_np(-1);
            errno = err;
        }
    }

    QoreThreadCwdHelper(const QoreThreadCwdHelper&) = delete;
    QoreThreadCwdHelper& operator=(const QoreThreadCwdHelper&) = delete;

    //! returns true if the working directory of the thread is the directory given
    DLLLOCAL operator bool() const {
        return set;
    }

private:
    int (*fchdir_np)(int);
    bool set = false;
};
#endif

//! Pins a UNIX socket path that the sandbox rules allowed, and gives the address that reaches it (qore#7518)
/** @param bind true for a bind (the socket file is created), false for a connection
    @param addr the address to bind or connect to, set here
    @param upin the pin, which must be kept until the bind or connection is made

    @return 0 for OK, -1 if an exception has been raised (a denial, or the error of the operation)
*/
DLLLOCAL int qore_socket_pin_unix_path(QoreSandboxManager& sm, const char* path, bool bind, struct sockaddr_un& addr,
        QoreUnixSocketPin& upin, ExceptionSink* xsink);

class SocketConnectUnixPollState : public AbstractPollState {
public:
    DLLLOCAL SocketConnectUnixPollState(ExceptionSink* xsink, qore_socket_private* sock, const char* name,
            int type = SOCK_STREAM, int protocol = 0, QoreSandboxManager* sandbox_manager = nullptr);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

private:
    qore_socket_private* sock;
    std::string name;
    struct sockaddr_un addr;
    //! the address connected to: that of the path pinned under a sandbox policy, otherwise \a addr (qore#7518)
    struct sockaddr_un conn_addr;
    //! the path pinned under a sandbox policy (qore#7518)
    QoreUnixSocketPin upin;
    int state = SCIPS_CONNECT;
    //! The @ref qore_socket_private::fd_generation "generation" of the socket's descriptor since the connection gave
    //! it one (or since it started): a close of the socket changes it, and the connection then fails (qore#7156)
    uint32_t sock_gen = 0;

    DLLLOCAL int doConnect(ExceptionSink* xsink);

    //! Raises SOCKET-CLOSED and returns true if the socket was closed since the connection gave it its descriptor
    /** @param fd the descriptor of the caller's hold (IoUseHelper), taken before the call
    */
    DLLLOCAL bool closedSinceStart(int fd, ExceptionSink* xsink);

    // returns 0 = connected, 1 = try again, -1 = error
    DLLLOCAL int checkConnection(ExceptionSink* xsink);
};
#endif

//! Holds a counted reference to a qore_socket_private and an in-flight SSLSocketHelper
//! until the TLS handshake completes; clears (or closes, for layered TLS) the matching
//! pending session on failure, abandonment, or constructor exception unwind (qore#8305).
class PendingSslHandshake {
public:
    DLLLOCAL PendingSslHandshake(qore_socket_private* sock, bool close_on_clear = false);
    DLLLOCAL ~PendingSslHandshake();

    PendingSslHandshake(const PendingSslHandshake&) = delete;
    PendingSslHandshake& operator=(const PendingSslHandshake&) = delete;

    DLLLOCAL qore_socket_private* getSocket() const {
        return sock;
    }

    DLLLOCAL SSLSocketHelper* getSsl() const {
        return ssl;
    }

    //! Takes ownership of an already-counted SSLSocketHelper reference for the pending handshake
    DLLLOCAL void arm(SSLSocketHelper* s) {
        assert(!ssl);
        ssl = s;
    }

    //! Clears (or closes, for layered TLS) the matching SSLSocketHelper on the socket and drops the ref
    DLLLOCAL void clear();

    //! Releases the handshake's own reference once the handshake has succeeded
    DLLLOCAL void release();

private:
    qore_socket_private* sock;
    SSLSocketHelper* ssl = nullptr;
    bool close_on_clear;
};

class SocketConnectSslPollState : public AbstractPollState {
public:
    /** @param to_target false for a connection to an HTTPS proxy, which must not negotiate the protocols meant for
        the target server, and to which a certificate pinned on the socket does not apply (qore#8723)
    */
    DLLLOCAL SocketConnectSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
            QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr, bool to_target = true);

    DLLLOCAL virtual ~SocketConnectSslPollState();

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

private:
    PendingSslHandshake pending_ssl;

    // returns 0 = connected, 1 = try again, -1 = error
    DLLLOCAL int checkConnection(ExceptionSink* xsink);
};

//! Starts a client TLS connection carried by the TLS connection that the socket already has
/** The new connection replaces the socket's TLS connection, which then carries it; see
    SSLSocketHelper::setLayeredClient()

    @since %Qore 3.0
*/
class SocketConnectLayeredSslPollState : public AbstractPollState {
public:
    DLLLOCAL SocketConnectLayeredSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
            QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr);

    DLLLOCAL virtual ~SocketConnectLayeredSslPollState();

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

private:
    PendingSslHandshake pending_ssl;
};

class SocketAcceptPollState : public AbstractPollState {
public:
    DLLLOCAL SocketAcceptPollState(ExceptionSink* xsink, qore_socket_private* sock, SocketSource* source = nullptr);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the socket descriptor after a successful call to accept()
    DLLLOCAL int getDescriptor() const {
        return descriptor;
    }

private:
    qore_socket_private* sock;
    SocketSource* source = nullptr;
    int descriptor = -1;
};

class SocketAcceptSslPollState : public AbstractPollState {
public:
    DLLLOCAL SocketAcceptSslPollState(ExceptionSink* xsink, qore_socket_private* sock,
            QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr);

    DLLLOCAL virtual ~SocketAcceptSslPollState();

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
   DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

private:
    PendingSslHandshake pending_ssl;
};

class SocketShutdownSslPollState : public AbstractPollState {
public:
    DLLLOCAL SocketShutdownSslPollState(ExceptionSink* xsink, qore_socket_private* sock);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

private:
    qore_socket_private* sock;
};

class SocketSendPollState : public AbstractPollState {
public:
    DLLLOCAL SocketSendPollState(ExceptionSink* xsink, qore_socket_private* sock, const char* data, size_t size);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returnd the number of bytes sent so far
    DLLLOCAL size_t getBytesSent() const {
        return sent;
    }

    DLLLOCAL bool started() const { return sent || tls_write_pending; }

private:
    qore_socket_private* sock;
    const char* data;
    size_t size;
    size_t sent = 0;
    size_t tls_awaiting_drain = 0;
    bool tls_write_pending = false;
};

class SocketRecvPollState : public AbstractPollState {
public:
    DLLLOCAL SocketRecvPollState(ExceptionSink* xsink, qore_socket_private* sock, size_t size);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the data read
    DLLLOCAL virtual QoreValue takeOutput() {
        QoreValue rv = bin.release();
        bin = nullptr;
        return rv;
    }

    //! Returnd the number of bytes received so far
    DLLLOCAL size_t getBytesReceived() const {
        return received;
    }

    DLLLOCAL bool mustCloseOnAbort() const { return getBytesReceived() || retry_tls_read; }

private:
    //! Receives data; continuePoll() records received data on the socket
    DLLLOCAL int continuePollIntern(ExceptionSink* xsink);

    //! Makes room in the buffer for more data
    /** @return -1 if the memory cannot be allocated: a SOCKET-RECV-ERROR exception is raised, the data received is
        lost, and the connection is shut down, as the rest of the data cannot be told apart from what follows it
    */
    DLLLOCAL int grow(ExceptionSink* xsink, int fd);

    //! the most memory allocated for the data before any of it has been received
    /** The size to receive can come from the peer (a Content-Length or a chunk size), so the buffer grows as the
        data arrives instead of being allocated for the whole size at once (issue 7417)
    */
    static constexpr size_t MaxPrealloc = 1024 * 1024;

    qore_socket_private* sock;
    SimpleRefHolder<BinaryNode> bin;
    size_t size;
    //! the size of the buffer allocated for the data
    size_t allocated = 0;
    bool retry_tls_read = false;
    //! true if the buffer could not grow: the data received is lost, and the read cannot continue
    bool failed = false;
    size_t received = 0;
};

class SocketRecvSomePollState : public AbstractPollState {
public:
    DLLLOCAL SocketRecvSomePollState(ExceptionSink* xsink, qore_socket_private* sock, size_t size);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the data read
    DLLLOCAL virtual QoreValue takeOutput() {
        QoreValue rv = bin.release();
        bin = nullptr;
        return rv;
    }

    //! Returns the number of bytes received
    DLLLOCAL size_t getBytesReceived() const {
        return bin ? bin->size() : 0;
    }

    //! Exchanges a DEFAULT_SOCKET_BUFSIZE buffer with the I/O thread driving HTTP/2.
    DLLLOCAL void swapReadBuffer(std::unique_ptr<char[]>& spare) { rbuf.swap(spare); }

    DLLLOCAL bool mustRetryTlsRead() const { return retry_tls_read; }

    DLLLOCAL bool mustCloseOnAbort() const { return getBytesReceived() || retry_tls_read; }

private:
    //! Receives data; continuePoll() records received data on the socket
    DLLLOCAL int continuePollIntern(ExceptionSink* xsink);

    qore_socket_private* sock;
    SimpleRefHolder<BinaryNode> bin;
    size_t size;
    //! the receive buffer, allocated on first use with the size of one read; on the heap rather than the stack of
    //! the thread that drives the operation (an I/O thread or a handler thread with a small stack)
    std::unique_ptr<char[]> rbuf;
    bool io = false;
    bool retry_tls_read = false;
};

class SocketRecvPacketPollState : public AbstractPollState {
public:
    //! Creates the state; if max_size is not 0, no more than max_size bytes are taken from the socket
    /** @param buffer if given, the data is appended to it; the state must be the only one that uses it until it is
        destroyed; the caller's reference is taken
    */
    DLLLOCAL SocketRecvPacketPollState(ExceptionSink* xsink, qore_socket_private* sock, size_t max_size = 0,
            BinaryNode* buffer = nullptr);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the data read
    DLLLOCAL virtual QoreValue takeOutput() {
        QoreValue rv = bin.release();
        bin = nullptr;
        return rv;
    }

    //! Returnd the number of bytes received so far
    DLLLOCAL size_t getBytesReceived() const {
        size_t len = bin ? (retrying ? retry_offset : bin->size()) : 0;
        // the buffer is empty after an allocation error
        return len > start_size ? len - start_size : 0;
    }

    //! Returns the number of bytes that were in the buffer before
    DLLLOCAL size_t getStartSize() const { return start_size; }

    DLLLOCAL bool mustCloseOnAbort() const { return getBytesReceived() || retrying; }

private:
    //! Receives data; continuePoll() records received data on the socket
    DLLLOCAL int continuePollIntern(ExceptionSink* xsink);

    qore_socket_private* sock;
    SimpleRefHolder<BinaryNode> bin;
    bool io = false;
    bool retrying = false;
    size_t retry_offset = 0; // logical length while the remainder is reserved for an unfinished TLS read
    size_t start_size; // the size of the data that was in the buffer before
    size_t max_size; // the most bytes to take; 0 = no limit

    //! The size of the next read, if a maximum was given
    size_t next_size = DEFAULT_SOCKET_BUFSIZE;
    //! The largest size of one read
    static constexpr size_t MaxReadSize = 1024 * 1024;

    //! Returns the size of the next read; it does not change while a TLS read is repeated
    DLLLOCAL size_t getReadSize(size_t realsize) const {
        return max_size ? QORE_MIN(max_size - (realsize - start_size), next_size) : DEFAULT_SOCKET_BUFSIZE;
    }

    //! Returns the size to allocate for the given size of the data
    /** With a maximum, the sizes double up to the most that the buffer can have: a body that arrives in many reads, also
        in those of the operations that follow with the same buffer, is moved only a few times (an allocation of the
        same size again leaves the memory where it is).
    */
    DLLLOCAL size_t getAllocSize(size_t size) const {
        if (!max_size) {
            return size;
        }
        size_t rv = DEFAULT_SOCKET_BUFSIZE;
        while (rv < size && rv <= SIZE_MAX / 2) {
            rv *= 2;
        }
        return QORE_MAX(size, QORE_MIN(rv, start_size + max_size));
    }

    //! Makes the next read larger if the last one got all that it asked for: more data is there
    DLLLOCAL void adjustReadSize(size_t read_size, size_t received) {
        if (received == read_size && next_size < MaxReadSize) {
            next_size *= 2;
        }
    }

    //! Returns true if no more data may be taken
    DLLLOCAL bool isFull(size_t realsize) const {
        return max_size && realsize - start_size >= max_size;
    }
};

class SocketRecvUntilBytesPollState : public AbstractPollState {
public:
    DLLLOCAL SocketRecvUntilBytesPollState(ExceptionSink* xsink, qore_socket_private* sock, const char* bytes,
            size_t size);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the data read
    DLLLOCAL virtual QoreValue takeOutput() {
        size_t len = bin->size();
        BinaryNode* rv = new BinaryNode(bin->giveBuffer(), len);
        bin = nullptr;
        return rv;
    }

    //! Returnd the number of bytes received so far
    DLLLOCAL size_t getBytesReceived() const {
        return bin ? bin->size() : 0;
    }

    DLLLOCAL bool mustCloseOnAbort() const { return getBytesReceived() || retry_tls_read; }

    //! Limits the size of the data received, including the pattern, for the reader of an HTTP header or trailer
    //! section or of a line of a chunked body (qore#6867)
    /** An HTTP-HEADER-TOO-LARGE exception is raised, and no more data is read or kept, when the data received is
        larger than the limit.

        @param max_size the maximum size in bytes; 0 = no limit
        @param what what is read, for the exception: \c "header", \c "chunked body trailer" or \c "chunk size line"
    */
    DLLLOCAL void setLimit(size_t max_size, const char* what, size_t total_max = 0) {
        this->max_size = max_size;
        limit_what = what;
        limit_total = total_max ? total_max : max_size;
        line_limit = false;
        message_limit = false;
    }

    //! Limits the size of the data received for a reader of a message that can be large, such as the end of a POP3
    //! message (qore#6914)
    /** A SOCKET-RESPONSE-TOO-LARGE exception is raised, and no more data is read or kept, when the data received is
        larger than the limit.

        @param max_size the maximum size in bytes; 0 = no limit
    */
    DLLLOCAL void setMessageLimit(size_t max_size) {
        this->max_size = max_size;
        limit_total = max_size;
        line_limit = false;
        message_limit = true;
    }

    //! Ends the data at the end of an HTTP/1.x header section instead of at the pattern (qore#7491)
    /** The header ends at its first empty line, where a line ends with LF, which a CR can precede (RFC 9112 section
        2.2): at the first \c "\n\n" or \c "\n\r\n", so that \c "\r\n\r\n", \c "\r\n\n", \c "\n\r\n"
        and \c "\n\n" all end it, where the parser of the header (qore_socket_private::checkHttpFieldLines()) finds
        its end.  A CR that no LF follows does not end a line; the parser refuses it.  The pattern must be
        \c "\r\n\r\n", whose matches this includes.
    */
    DLLLOCAL void setHttpHeaderEnd() {
        assert(size == 4 && !memcmp(bytes, "\r\n\r\n", 4));
        http_header_end = true;
    }

private:
    //! Receives data; continuePoll() records received data on the socket
    DLLLOCAL int continuePollIntern(ExceptionSink* xsink);

    //! the limit of the size of the data received (0 = none)
    size_t max_size = 0;
    //! what is read, for the exception raised when the limit is exceeded
    const char* limit_what = nullptr;
    //! the limit of the whole section, for the exception, when the data is a part of a section
    size_t limit_total = 0;
    //! true if the limit is the maximum line size of the socket (a read until a line terminator; qore#6914)
    bool line_limit = false;
    //! true if the limit is that of a message (qore#6914)
    bool message_limit = false;
    //! true if the data ends at the end of an HTTP/1.x header section (qore#7491); see setHttpHeaderEnd()
    bool http_header_end = false;

    qore_socket_private* sock;
    // we are using QoreStringNode as it has a much better append / concat implementation than BinaryNode
    SimpleRefHolder<QoreStringNode> bin;
    const char* bytes;
    size_t size;
    bool retry_tls_read = false;
    size_t matched = 0;
    //! The KMP failure table of the pattern, or nullptr when it is all 0 (issue #6325)
    /** fail[i] is the length of the longest proper prefix of bytes[0..i] that is also a suffix of it: after a
        mismatch with \c matched bytes matched, the match falls back to fail[matched - 1] bytes and the same byte is
        compared again, so that a pattern whose start occurs again in it (\c "\r\n.\r\n", \c "\r\n\r\n") is found
        at its first occurrence.  A pattern with no such prefix (most patterns) needs no table: the fallback is 0.
    */
    std::unique_ptr<size_t[]> fail;

    DLLLOCAL int doRecv(ExceptionSink* xsink);
};

//! Non-blocking recvfrom() for UDP datagram sockets
/** Receives a single datagram and captures the source address.
    Returns data as a BinaryNode and source address info as a QoreHashNode
    via takeOutput() (returns a list: [binary data, hash address_info]).

    @since %Qore 3.0
*/
class SocketRecvFromPollState : public AbstractPollState {
public:
    DLLLOCAL SocketRecvFromPollState(ExceptionSink* xsink, qore_socket_private* sock, size_t max_size);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the received data as a DatagramInfo hash
    DLLLOCAL virtual QoreValue takeOutput();

    //! Returns the number of bytes received
    DLLLOCAL size_t getBytesReceived() const {
        return received;
    }

private:
    qore_socket_private* sock;
    SimpleRefHolder<BinaryNode> bin;
    QoreHashNode* output = nullptr;     //!< Built in continuePoll() with the caller's xsink
    size_t max_size;
    size_t received = 0;
    struct sockaddr_storage src_addr;
    socklen_t src_addr_len = sizeof(struct sockaddr_storage);
    bool io = false;

    //! Build the typed DatagramInfo output hash (requires valid xsink)
    DLLLOCAL void buildOutput(ExceptionSink* xsink);
};

//! Non-blocking sendto() for UDP datagram sockets
/** Sends a datagram to the specified address.

    @since %Qore 3.0
*/
class SocketSendToPollState : public AbstractPollState {
public:
    //! "bin" must be passed already referenced; this class takes ownership of the reference
    DLLLOCAL SocketSendToPollState(ExceptionSink* xsink, qore_socket_private* sock, BinaryNode* bin,
        const struct sockaddr* dest_addr, socklen_t dest_addr_len);

    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL virtual int continuePoll(ExceptionSink* xsink);

    //! Returns the number of bytes sent so far
    DLLLOCAL size_t getBytesSent() const {
        return sent;
    }

private:
    qore_socket_private* sock;
    SimpleRefHolder<BinaryNode> bin;    //!< Owns a reference to the data being sent
    const char* data;
    size_t size;
    size_t sent = 0;
    struct sockaddr_storage dest_addr;
    socklen_t dest_addr_len;
};


//! Holds the HTTP/2 session of a socket: the reference is changed and copied under a lock, and the session is
//! released outside it
/** The session is replaced or cleared by the thread that owns the connection while other threads copy the reference
    (for example, the I/O thread that closes the socket), and a plain @c std::shared_ptr is not safe for that.  The
    lock is a leaf: nothing else is acquired while it is held.

    When a session leaves the holder (take(), reset(), or a replacement by another session), the holder keeps the
    records of the close frames of the session's WebSocket streams in the same step, until the next session leaves
    it, so that a stream context created after the session ended still gets its stream's record
    (getWebSocketCloseRecord(), #6077): with no step between the two, there is no moment in which neither the session
    nor the holder answers for the records (qore#8476).  The records kept are looked up by stream ID only: they
    answer for the streams of the connection whose session left the holder last, which is the connection of a server
    socket; a client socket whose next connection has no session yet would find the records of its previous one
    for stream IDs that the two connections share.
*/
class H2SessionHolder {
public:
    //! Returns a reference to the session, or an empty pointer
    DLLLOCAL Http2SessionPtr get() const {
        std::lock_guard<std::mutex> lck(m);
        return p;
    }

    DLLLOCAL operator Http2SessionPtr() const {
        return get();
    }

    DLLLOCAL explicit operator bool() const {
        std::lock_guard<std::mutex> lck(m);
        return (bool)p;
    }

    DLLLOCAL bool operator!() const {
        return !static_cast<bool>(*this);
    }

    //! Returns the result of a test of the session, false without one
    /** For a caller that must not hold a reference, as the last one destroys the session: \a test runs with the lock
        held, and must not lock anything.  A registration check that must not wait calls this too: the lock is held only
        while the pointer is copied or replaced and by such a test, never while anything is waited for or released
    */
    template <typename F>
    DLLLOCAL bool test(F test) const {
        std::lock_guard<std::mutex> lck(m);
        return p && test(*p);
    }

    DLLLOCAL H2SessionHolder& operator=(Http2SessionPtr n) {
        // the previous session and records are released after the lock
        Http2SessionPtr old;
        std::shared_ptr<Http2WebSocketCloseRecords> old_records;
        {
            std::lock_guard<std::mutex> lck(m);
            if (p != n) {
                retireLocked(old, old_records);
            }
            p = std::move(n);
        }
        return *this;
    }

    //! Releases the reference
    DLLLOCAL void reset() {
        take();
    }

    //! Returns the reference and leaves the holder empty
    DLLLOCAL Http2SessionPtr take() {
        Http2SessionPtr old;
        std::shared_ptr<Http2WebSocketCloseRecords> old_records;
        {
            std::lock_guard<std::mutex> lck(m);
            retireLocked(old, old_records);
        }
        return old;
    }

    //! Returns the record of the close frame of a WebSocket stream (#6077)
    /** The record comes from the session if the holder has one, or else from the records of the last session that
        left the holder; both are read in one step, so a session that leaves the holder meanwhile is answered for by
        one of them.

        @param stream_id the stream ID
        @param create true to create the record if the stream has none (when the frame state is registered); only
        with a session

        @return a reference to the stream's record, or an empty reference if it has none (or there is no session
        and \a create is true)
    */
    DLLLOCAL WebSocketCloseRecordRef getWebSocketCloseRecord(int32_t stream_id, bool create) const {
        Http2SessionPtr session;
        std::shared_ptr<Http2WebSocketCloseRecords> records;
        {
            std::lock_guard<std::mutex> lck(m);
            if (p) {
                session = p;
            } else if (!create) {
                records = ended_ws_close_records;
            }
        }
        if (session) {
            return session->getWebSocketCloseRecord(stream_id, create);
        }
        return records ? records->get(stream_id) : WebSocketCloseRecordRef();
    }

private:
    mutable std::mutex m;
    Http2SessionPtr p;
    //! The records of the close frames of the WebSocket streams of the last session that left the holder
    std::shared_ptr<Http2WebSocketCloseRecords> ended_ws_close_records;

    //! Moves the session to \a old and, if there is one, keeps its records in place of the ones before, which are
    //! moved to \a old_records; the lock must be held, and the caller releases both after it
    DLLLOCAL void retireLocked(Http2SessionPtr& old, std::shared_ptr<Http2WebSocketCloseRecords>& old_records)
            noexcept {
        if (p) {
            old_records = std::move(ended_ws_close_records);
            ended_ws_close_records = p->getWebSocketCloseRecords();
        }
        old.swap(p);
    }
};

struct qore_socket_private : public QoreReferenceCounter {
    friend class PrivateQoreSocketTimeoutHelper;
    friend class PrivateQoreSocketThroughputHelper;

    // for client certificate capture
    static thread_local constinit qore_socket_private* current_socket;

    //! The socket's descriptor, or @ref QORE_INVALID_SOCKET if the socket is closed
    /** Read without a lock, for example by isOpen(), while another thread closes the socket, which sets it with
        @ref close_m held, so it is atomic.  An I/O call uses the descriptor through an IoUseHelper, which keeps it
        open while the call runs.
    */
    std::atomic<int> sock;
    int sfamily, port, stype, sprot;

    //! Sockets that hold the port of a TCP socket bound to a name on the name's addresses in other address families
    /** Bound but not listening, so a connection to such an address is refused and a client connecting to the name
        falls back to the bound address instead of reaching another listener on the same port number; closed with
        the socket.  See qore_socket_bind_inet_resolved_direct().
    */
    std::vector<int> bind_reservations;

    // issue #3558: connection sequence to show when a connection has been reestablished
    int64 connection_id = 0;

    //! changed and read by any thread that uses the socket
    std::atomic<const QoreEncoding*> enc;

    //! Per-connection text-start state for generic UTF-16/UTF-32 encodings (qore#8761).
    //! Leaf lock: never acquires another lock, allocates, or throws while held.
    QoreThreadLock recv_text_enc_m;
    const QoreEncoding* recv_text_enc = nullptr;
    bool recv_text_started = false;
    uint64_t recv_text_enc_gen = 0;

    DLLLOCAL void resetRecvTextEncoding() {
        AutoLocker al(recv_text_enc_m);
        recv_text_enc = nullptr;
        recv_text_started = false;
        ++recv_text_enc_gen;
    }

    DLLLOCAL void setEncoding(const QoreEncoding* id) {
        AutoLocker al(recv_text_enc_m);
        enc.store(id, std::memory_order_release);
        recv_text_enc = nullptr;
        recv_text_started = false;
        ++recv_text_enc_gen;
    }

    DLLLOCAL const QoreEncoding* resolveRecvStringEncoding(const QoreEncoding* target_enc, const char* data,
            size_t len);

    std::string socketname;
    //! the directory of the socket file of a UNIX socket bound under a sandbox policy, and its name there, from
    //! which the socket file is removed on close (qore#7518); -1 if none
    int socket_dirfd = -1;
    std::string socket_leaf;
    // issue #3053: client target for SNI
    std::string client_target;
    //! The TLS connection of the socket, if any
    /** Set and cleared with @ref close_m held.  Another thread can close the socket, which releases the connection,
        at any time, so the connection is only used through a reference taken with @ref close_m held (see getSsl() and
        IoUseHelper); the pointer itself is read without the lock only to tell whether the socket has a TLS
        connection.
    */
    std::atomic<SSLSocketHelper*> ssl{nullptr};

    //! Returns true if the socket has a TLS connection; for a step of a poll operation of the socket
    /** QoreSocket::isSecure() asks the socket's I/O thread when it is called on another thread, which a step on a
        callback worker, or the initialization of an operation on the thread that creates it, must not do: the round
        trip is refused there, and isSecure() reports false.  The state is read directly, as the I/O thread does.
    */
    DLLLOCAL bool hasSsl() const {
        return ssl.load(std::memory_order_acquire) != nullptr;
    }
    mutable QoreThreadLock tls_state_cache_m;
    mutable std::string ssl_cipher_name_cache;
    mutable std::string ssl_cipher_version_cache;

    //! The generation of the socket's TLS state: advanced whenever the cipher of the connection can change
    /** Advanced after the TLS connection is created, replaced or released (@ref ssl changes) and when a TLS handshake
        on it starts or completes (see SSLSocketHelper::infoCallback()), so the cipher name and version cached by
        cacheTlsCipher() for threads other than the socket's I/O thread are valid as long as it does not change.

        @since %Qore 3.0
    */
    std::atomic<uint64_t> tls_state_gen{1};

    //! The TLS state generation that the cached cipher name and version were read in; 0 = none
    /** Guarded by @ref tls_state_cache_m.
    */
    mutable uint64_t tls_cipher_gen = 0;
    //! The cached cipher name; guarded by @ref tls_state_cache_m
    mutable std::string tls_cipher_name;
    //! The cached cipher version; guarded by @ref tls_state_cache_m
    mutable std::string tls_cipher_version;
    //! True if the connection had a cipher name when it was cached; guarded by @ref tls_state_cache_m
    mutable bool tls_cipher_name_set = false;
    //! True if the connection had a cipher version when it was cached; guarded by @ref tls_state_cache_m
    mutable bool tls_cipher_version_set = false;
    //! Serialises releasing the descriptor with every other use of it that is made without the outer lock
    /** Two paths can reach close_internal() on the same socket without holding any shared lock: the I/O thread
        running an H2 client abort → current_op->abort → socket->close, and an app-thread disconnect / HTTPClient
        destructor calling socket->close directly; @ref prepareForClose() also shuts the descriptor down without the
        outer lock by design.

        The system gives the lowest free descriptor number to the next socket or file opened by any thread, so a
        descriptor number read before a concurrent close can already belong to another connection when it is used:
        closing or shutting it down again would close or break that connection.  Every release of the descriptor
        (@ref close_and_reset(), @ref replaceDescriptor()) and every <tt>::shutdown()</tt> made without the outer lock
        therefore happen under this lock, and a release happens exactly once.  It also serialises the SSL
        shutdown/deref pair, which crashed inside SSL_shutdown on freed state when two closers both saw an SSL
        object (CI job 170545), with the references that other threads take to the TLS connection (getSsl(),
        IoUseHelper), and the uses of the descriptor by I/O calls with its release (@ref shared_fd).

        No blocking I/O and no code that can release Qore objects run while this lock is held, so it can be
        acquired without the outer lock and while the outer lock is held.
    */
    QoreThreadLock close_m;

    //! A reference to the TLS connection of a socket, released when the object is destroyed
    class SslRef {
    public:
        DLLLOCAL SslRef() = default;

        //! Takes over a reference
        DLLLOCAL explicit SslRef(SSLSocketHelper* ssl) : ssl(ssl) {
        }

        DLLLOCAL SslRef(SslRef&& old) noexcept : ssl(old.ssl) {
            old.ssl = nullptr;
        }

        DLLLOCAL ~SslRef() {
            if (ssl) {
                ssl->deref();
            }
        }

        SslRef(const SslRef&) = delete;
        SslRef& operator=(const SslRef&) = delete;
        SslRef& operator=(SslRef&&) = delete;

        DLLLOCAL SSLSocketHelper* operator->() const {
            assert(ssl);
            return ssl;
        }

        DLLLOCAL explicit operator bool() const {
            return ssl != nullptr;
        }

        DLLLOCAL SSLSocketHelper* get() const {
            return ssl;
        }

        //! Gives up the reference without releasing it and returns the connection
        DLLLOCAL SSLSocketHelper* release() {
            SSLSocketHelper* rv = ssl;
            ssl = nullptr;
            return rv;
        }

        //! Takes over a reference; the object must not hold one
        DLLLOCAL void assign(SSLSocketHelper* s) {
            assert(!ssl);
            ssl = s;
        }

    private:
        SSLSocketHelper* ssl = nullptr;
    };

    //! Returns a reference to the TLS connection of the socket, or an empty reference if the socket has none
    /** The reference keeps the connection valid while another thread closes the socket.
    */
    DLLLOCAL SslRef getSsl();

    //! Clears the socket's TLS state if it is still \a expected_ssl (used when a TLS handshake fails or is aborted
    //! before completing, qore#8305)
    DLLLOCAL void clearSsl(SSLSocketHelper* expected_ssl);

    //! Closes the socket and clears its TLS state if it is still \a expected_ssl (used when a layered TLS-over-TLS
    //! handshake fails or is aborted, since the underlying descriptor carries an outer TLS proxy session and cannot
    //! carry raw application I/O, qore#8305)
    DLLLOCAL void closeIfMatchingSsl(SSLSocketHelper* expected_ssl);

    //! A descriptor of the socket, shared by the socket with the I/O calls that use it
    /** When the socket is closed while an I/O call uses its descriptor, the descriptor is shut down, which makes the
        call fail, but it is closed only when the last call using it ends: the system gives the lowest free descriptor
        number to the next socket or file opened by any thread, so a call still using the number of a closed
        descriptor could read from or write to another connection.  close_on_release is set when the socket was
        closed while I/O calls or event loop registrations used the descriptor: the last one closes it.
    */
    typedef QoreSharedDescriptor SharedDescriptor;

    //! The socket's descriptor as shared with the I/O calls using it; guarded by @ref close_m
    /** Created by the first IoUseHelper for the descriptor; every copy is made and released with @ref close_m held,
        so its use count tells whether an I/O call uses the descriptor.  The only other references are the holds that
        event loops took of an owned descriptor before the socket adopted it (setDescriptor(), replaceDescriptor()),
        which are released without the lock: when one is released while the socket is closed, either the close or
        the last hold closes the descriptor, never both.
    */
    std::shared_ptr<SharedDescriptor> shared_fd;

    //! The fork generation of the process that opened or was given the descriptor; guarded by @ref close_m
    /** See qore_fork_get_generation() and @ref isInheritedLocked()
    */
    unsigned sock_fork_generation = qore_fork_get_generation();

    //! Returns true if the descriptor was inherited from the parent process, which called fork()
    /** The connection or listener is then the parent's too: a close in this process closes this process's descriptor
        and changes nothing else.  <tt>::shutdown()</tt>, a TLS alert or the removal of a UNIX socket's file would end
        it for the parent and every other process that has it (qore#10143).  @ref close_m must be held, or no other
        thread can use the socket.
    */
    DLLLOCAL bool isInheritedLocked() const {
        return sock_fork_generation != qore_fork_get_generation();
    }

    //! Returns the shared descriptor for a new use of the socket's descriptor in this process
    /** @ref close_m must be held, and the socket must have a descriptor.  The first use in a child process created
        with fork() makes a new object, as the uses of the parent's threads are never released in the child.
    */
    DLLLOCAL const std::shared_ptr<SharedDescriptor>& getSharedDescriptorLocked() {
        assert(sock != QORE_INVALID_SOCKET);
        if (!shared_fd || shared_fd->fd != sock || shared_fd->fork_generation != qore_fork_get_generation()) {
            shared_fd = std::make_shared<SharedDescriptor>(sock);
        }
        return shared_fd;
    }

    //! Keeps the descriptor and the TLS connection of a socket valid for an I/O call
    /** Another thread can close the socket while the call runs: the call then fails, but neither its descriptor
        number nor its TLS connection can be released while it uses them.  Taken with @ref close_m held, so the
        descriptor and the connection are those of the same open connection, or neither if the socket was closed.
    */
    class IoUseHelper {
    public:
        DLLLOCAL IoUseHelper(qore_socket_private& priv);

        DLLLOCAL ~IoUseHelper();

        IoUseHelper(const IoUseHelper&) = delete;
        IoUseHelper& operator=(const IoUseHelper&) = delete;

        //! Returns the TLS connection, or nullptr if the socket has none or was closed
        DLLLOCAL SSLSocketHelper* getSsl() const {
            return ssl.get();
        }

        //! Returns the descriptor, or @ref QORE_INVALID_SOCKET if the socket was closed
        DLLLOCAL int getDescriptor() const {
            return fd ? fd->fd : QORE_INVALID_SOCKET;
        }

    private:
        qore_socket_private& priv;
        std::shared_ptr<SharedDescriptor> fd;
        SslRef ssl;
    };

    //! Keeps the socket's descriptor open while the async I/O controller has it registered in an event loop
    /** The system gives the lowest free descriptor number to the next socket or file opened by any thread, so an
        event loop that still has the number of a descriptor that another thread closed registered would remove or
        change the registration of the connection that got the number next (seen as a TSan race between
        epoll_ctl() on the I/O thread and socket() on another thread).  While a hold exists, a close of the socket
        shuts the descriptor down, which wakes the operations that wait on it, and the release of the last hold or
        I/O use closes it, as for an I/O call (see IoUseHelper).  Taken and released with @ref close_m held.
    */
    class DescriptorHold {
    public:
        //! Takes a hold of the socket's descriptor if it is still \a fd
        /** @return the hold, or nullptr if the socket was closed or has another descriptor: the number may already
            belong to another connection
        */
        DLLLOCAL static std::shared_ptr<DescriptorHold> take(qore_socket_private& priv, int fd);

        //! Releases the hold; closes the descriptor if the socket gave it up and this was its last use
        DLLLOCAL ~DescriptorHold();

        DescriptorHold(const DescriptorHold&) = delete;
        DescriptorHold& operator=(const DescriptorHold&) = delete;

        DLLLOCAL DescriptorHold(qore_socket_private& priv, std::shared_ptr<SharedDescriptor> fd);

        //! Sets the function that a close of the socket that gives the descriptor up runs (once the close lock is
        //! released) while this hold exists; runs it at once if the socket already gave the descriptor up
        DLLLOCAL void setCloseWake(std::function<void()> wake);

        //! The deleter of the holds that take() makes, which identifies them (see qore_descriptor_hold_set_close_wake())
        struct Deleter {
            DLLLOCAL void operator()(DescriptorHold* h) const {
                delete h;
            }
        };

    private:
        //! the socket, referenced
        qore_socket_private* priv;
        std::shared_ptr<SharedDescriptor> fd;
        //! the function that a close runs, if any; also in the descriptor's close_wakes
        std::shared_ptr<std::function<void()>> close_wake;
    };

    using CloseWakes = std::vector<std::shared_ptr<std::function<void()>>>;
    //! Waits on a socket without a descriptor (e.g. during DNS resolution), or for no event; protected by close_m.
    CloseWakes generation_wakes;
#ifdef DEBUG
    //! A single allocation failure in the registration of this socket's next generation wake.
    enum class WakeAllocation { None, Callback, SocketList, OperationMap, Recheck };
    std::atomic<WakeAllocation> dbg_wake_failure{WakeAllocation::None};

    DLLLOCAL void dbgCheckWakeAllocation(WakeAllocation point) {
        if (dbg_wake_failure.compare_exchange_strong(point, WakeAllocation::None, std::memory_order_relaxed)) {
            throw std::bad_alloc();
        }
    }
#endif

    //! Registers a one-shot wake for the next close if the socket still has no descriptor.
    //! Releasing the returned hold unregisters it.
    /** @param wake the function that the close runs
        @param open if true, the wake is registered only if the socket has a descriptor instead; the hold does not keep
        the descriptor open

        @return the hold, or nullptr if the socket is not in the state given
    */
    DLLLOCAL std::shared_ptr<void> holdGenerationWake(std::function<void()> wake, bool open = false);

    //! the wakes that a close that gave the descriptor up while it was held runs once @ref close_m is released
    CloseWakes pending_close_wakes;

    //! Runs the wakes of a close that gave the descriptor up while it was held; called without @ref close_m held
    DLLLOCAL void runPendingCloseWakes() {
        std::vector<std::shared_ptr<std::function<void()>>> wakes;
        {
            CloseLockHelper cl(*this);
            wakes.swap(pending_close_wakes);
        }
        runCloseWakes(wakes);
    }

    DLLLOCAL static void runCloseWakes(const CloseWakes& wakes) {
        if (wakes.empty()) {
            return;
        }
#ifdef DEBUG
        if (void (*hook)() = qore_dbg_before_close_wakes.load(std::memory_order_acquire)) {
            hook();
        }
#endif
        // nothing may leave a close, which a destructor can make
        for (auto& w : wakes) {
            try {
                (*w)();
            } catch (...) {
            }
        }
    }

    //! Holds @ref close_m for the scope of the object
    class CloseLockHelper {
    public:
        DLLLOCAL CloseLockHelper(qore_socket_private& priv) : priv(priv) {
#ifdef DEBUG
            priv.dbgNoteCloseLockWait();
#endif
            priv.close_m.lock();
        }

        DLLLOCAL ~CloseLockHelper() {
            priv.close_m.unlock();
        }

        CloseLockHelper(const CloseLockHelper&) = delete;
        CloseLockHelper& operator=(const CloseLockHelper&) = delete;

    private:
        qore_socket_private& priv;
    };

#ifdef DEBUG
    //! Debug-only: called by close_and_reset_locked() after the descriptor is closed and before it is reset
    /** Lets a test reuse the released descriptor number and start a racing close at the exact point where a close
        without @ref close_m would act on the reused number.
    */
    std::function<void()> dbg_after_fd_release;

    //! Debug-only: run once at the start of the next SSL I/O call on the socket; set with dbgSetBeforeSslIo()
    /** Lets a test close the socket from another thread at the point where an I/O call is about to use the TLS
        connection.  Guarded by @ref dbg_close_lock_m.
    */
    std::function<void()> dbg_before_ssl_io;
    //! Debug-only: true while @ref dbg_before_ssl_io is set, so the I/O calls of other sockets do not lock
    std::atomic<bool> dbg_before_ssl_io_set{false};

    //! Debug-only: when set, closing the socket resets the connection at once (\c SO_LINGER with a zero timeout)
    /** The TLS close_notify alert and the shutdown that a close makes first are skipped: the shutdown of the read
        side discards unread data on macOS, so the close would end the connection with a FIN instead of a reset.
        Tests use it to have a peer reset a connection deterministically; set by dbg_reset_socket().
    */
    std::atomic<bool> dbg_abortive_close{false};

    //! Debug-only: the next SSL write fails with SSL_ERROR_SSL while errno holds a peer-close error (a stale errno);
    //! one-shot, set with QoreSocketObject::dbgForceSslErrorSslAtNextWrite()
    std::atomic<bool> dbg_force_ssl_error_ssl{false};

    //! Debug-only: the next SSL read fails with SSL_ERROR_SSL and an empty error queue, as OpenSSL 4.0 refuses an
    //! operation on a connection that an earlier fatal error ended (qore#8477); one-shot, set with
    //! QoreSocketObject::dbgForceSslReadRefused()
    std::atomic<bool> dbg_force_ssl_read_refused{false};

    //! Debug-only: the next accept() on the listening socket fails with this error before it takes a connection from
    //! the queue (0 = none); one-shot, set with dbg_force_accept_error() (qore#9470)
    std::atomic<int> dbg_accept_errno{0};

    //! Debug-only: the number of connections accepted from the listening socket whose setup by an HTTP accept
    //! operation fails next, as when the peer reset the connection right after it was accepted (qore#9470); set with
    //! dbg_force_accept_setup_error()
    std::atomic<int> dbg_accept_setup_failures{0};

    //! Debug-only: the error number with which the next write of the TLS transport fails without writing, or 0
    //! (qore#8477); one-shot, set with QoreSocketObject::dbgForceTlsTransportWriteError()
    std::atomic<int> dbg_tls_transport_write_error{0};

    //! Debug-only: the error number with which the write of a TLS 1.3 server's session tickets fails without
    //! writing, or 0 (qore#8477); one-shot, set with QoreSocketObject::dbgForceTlsTicketWriteError()
    std::atomic<int> dbg_tls_ticket_write_error{0};

    //! Debug-only: the next TLS write that can stage its ciphertext finds the socket buffer full, stages it, and the
    //! drain of the staged ciphertext then fails as when the peer reset the connection; one-shot, set with
    //! dbg_force_staged_write_failure()
    std::atomic<bool> dbg_force_staged_write_failure{false};

    //! Debug-only: every TLS write waits for the socket to be readable without writing (\c SOCK_POLLIN), as while the
    //! read of a partly received TLS record must be retried first, until a TLS read returns data; set with
    //! dbg_tls_write_waits_read() (qore#8065)
    std::atomic<bool> dbg_tls_write_waits_read{false};

    //! Debug-only: prepares an abortive close if one was requested; returns true if so (close_m held)
    DLLLOCAL bool dbgAbortiveCloseLocked() {
        if (!dbg_abortive_close.load(std::memory_order_acquire)) {
            return false;
        }
        struct linger l;
        l.l_onoff = 1;
        l.l_linger = 0;
        setsockopt(sock, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
        return true;
    }

    //! Debug-only: sets the hook run once at the start of the next SSL I/O call on the socket
    DLLLOCAL void dbgSetBeforeSslIo(std::function<void()> hook) {
        std::lock_guard<std::mutex> g(dbg_close_lock_m);
        dbg_before_ssl_io = std::move(hook);
        dbg_before_ssl_io_set.store(true, std::memory_order_release);
    }

    //! Debug-only: returns the hook set with dbgSetBeforeSslIo() and clears it
    DLLLOCAL std::function<void()> dbgTakeBeforeSslIo() {
        std::lock_guard<std::mutex> g(dbg_close_lock_m);
        std::function<void()> rv;
        rv.swap(dbg_before_ssl_io);
        dbg_before_ssl_io_set.store(false, std::memory_order_relaxed);
        return rv;
    }

    //! Debug-only: counts the acquisitions of @ref close_m that have started, for tests
    int dbg_close_lock_waits = 0;
    std::mutex dbg_close_lock_m;
    std::condition_variable dbg_close_lock_cond;

    DLLLOCAL void dbgNoteCloseLockWait() {
        std::lock_guard<std::mutex> g(dbg_close_lock_m);
        ++dbg_close_lock_waits;
        dbg_close_lock_cond.notify_all();
    }

    //! Debug-only: returns the number of acquisitions of @ref close_m that have started
    DLLLOCAL int dbgGetCloseLockWaits() {
        std::lock_guard<std::mutex> g(dbg_close_lock_m);
        return dbg_close_lock_waits;
    }

    //! Debug-only: waits until more than @a count acquisitions of @ref close_m have started or @a done returns true
    /** @a done is evaluated with the internal mutex held and must be made true by a call to
        @ref dbgNotifyCloseLockWaiters() after it changes
    */
    DLLLOCAL void dbgWaitForCloseLockWait(int count, const std::function<bool()>& done) {
        std::unique_lock<std::mutex> g(dbg_close_lock_m);
        // a loop, not wait() with a predicate: a lambda as a template argument of wait() makes libqore export that
        // instance (qore#8563)
        while (dbg_close_lock_waits <= count && !done()) {
            dbg_close_lock_cond.wait(g);
        }
    }

    //! Debug-only: wakes threads in @ref dbgWaitForCloseLockWait() after the condition they wait for changed
    DLLLOCAL void dbgNotifyCloseLockWaiters(const std::function<void()>& change) {
        std::lock_guard<std::mutex> g(dbg_close_lock_m);
        change();
        dbg_close_lock_cond.notify_all();
    }
#endif

    //! One-shot flag for the currently active fd: first @ref prepareForClose
    //! caller wins and performs the fd shutdown + H2 session-closed mark;
    //! subsequent callers in the same close race short-circuit.  Reset only
    //! after a new fd becomes active.
    std::atomic<bool> pre_close_interrupt_fired{false};
    //! ALPN protocols for TLS negotiation (HTTP/2 support)
    std::vector<std::string> alpn_protocols;

    //! A PEM file with the CA certificates that server certificates are verified against, if set
    /** if either this or @ref ssl_ca_path is set, the certificates are loaded instead of the default CA locations
    */
    std::string ssl_ca_file;
    //! A directory with hashed CA certificates that server certificates are verified against, if set
    std::string ssl_ca_path;
    //! An in-memory trust store that peer certificates are verified against, if set (qoretechnologies/qore#7248)
    /** Takes precedence over @ref ssl_ca_file and @ref ssl_ca_path; holds a reference
    */
    QoreSSLTrustStore* ssl_trust_store = nullptr;

    //! The trust store of the CA locations set under a sandbox policy, read when they were set (qore#7518)
    /** Used when no trust store is set (@ref ssl_trust_store); @ref ssl_ca_file and @ref ssl_ca_path are then empty, so
        that no file is read by its name when a certificate is verified; holds a reference
    */
    QoreSSLTrustStore* ssl_ca_trust_store = nullptr;
    //! The CA locations read into @ref ssl_ca_trust_store, for reporting only
    std::string ssl_ca_file_read;
    std::string ssl_ca_path_read;
    //! Generation counter bumped on every TLS or assumed-encoding setting change (qore#9674)
    std::atomic<uint64_t> tls_settings_gen{0};

    //! Sets the in-memory trust store; takes a reference to the new one and releases the old one
    DLLLOCAL void setSslTrustStore(QoreSSLTrustStore* ts) {
        if (ts) {
            ts->ref();
        }
        if (ssl_trust_store) {
            ssl_trust_store->deref();
        }
        ssl_trust_store = ts;
        tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
    }

    //! Sets the trust store of CA locations read under a sandbox policy, or clears it with nullptr (qore#7518)
    /** Takes a reference to the new one and releases the old one; a store clears the CA locations to read by name
    */
    DLLLOCAL void setSslCaTrustStore(QoreSSLTrustStore* ts, const char* ca_file, const char* ca_path) {
        // the names are set first: an allocation that fails leaves the slot unchanged
        std::string file_read = ts && ca_file ? ca_file : "";
        std::string path_read = ts && ca_path ? ca_path : "";
        ssl_ca_file_read.swap(file_read);
        ssl_ca_path_read.swap(path_read);
        if (ts) {
            ts->ref();
        }
        if (ssl_ca_trust_store) {
            ssl_ca_trust_store->deref();
        }
        ssl_ca_trust_store = ts;
        if (ts) {
            ssl_ca_file.clear();
            ssl_ca_path.clear();
        }
        tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
    }

    //! Returns the trust store that verifies peer certificates, if any: the one set, otherwise that of the CA
    //! locations read under a sandbox policy (qore#7518)
    DLLLOCAL QoreSSLTrustStore* getEffectiveTrustStore() const {
        return ssl_trust_store ? ssl_trust_store : ssl_ca_trust_store;
    }

    //! Returns the CA file to report: the one to read by name, or the one read under a sandbox policy
    DLLLOCAL const std::string& getReportedCaFile() const {
        return ssl_ca_trust_store ? ssl_ca_file_read : ssl_ca_file;
    }

    //! Returns the CA path to report: the one to read by name, or the one read under a sandbox policy
    DLLLOCAL const std::string& getReportedCaPath() const {
        return ssl_ca_trust_store ? ssl_ca_path_read : ssl_ca_path;
    }
    Queue* event_queue = nullptr,   //!< event queue
        * warn_queue = nullptr;     //!< warning queue
    //! protects event queue pointer, callback argument, and data flag lifetime
    mutable QoreThreadLock event_queue_m;
    //! protects warning queue pointer and callback argument lifetime
    mutable QoreThreadLock warning_queue_m;

    //! tracks nested active socket operation scopes (connect, send, recv) so composite poll ops emit once
    struct ActiveOpScope {
        static constexpr unsigned MAX_DEPTH = 4;
        const void* owners[MAX_DEPTH] = {nullptr, nullptr, nullptr, nullptr};
        unsigned depth = 0;
        int64 start_us = 0;
        int64 bytes = 0;

        DLLLOCAL bool begin(const void* owner) {
            for (unsigned i = 0; i < depth; ++i) {
                if (owners[i] == owner) {
                    return false;
                }
            }
            if (depth == 0) {
                start_us = q_get_monotonic_us();
                bytes = 0;
            }
            if (depth < MAX_DEPTH) {
                owners[depth++] = owner;
            }
            return depth == 1;
        }

        DLLLOCAL bool finish(const void* owner, int64 extra_bytes, int64& out_bytes, int64& out_dt) {
            int idx = -1;
            for (unsigned i = 0; i < depth; ++i) {
                if (owners[i] == owner) {
                    idx = (int)i;
                    break;
                }
            }
            if (idx < 0) {
                return false;
            }
            if (extra_bytes > 0) {
                bytes += extra_bytes;
            }
            for (unsigned i = (unsigned)idx; i + 1 < depth; ++i) {
                owners[i] = owners[i + 1];
            }
            owners[--depth] = nullptr;
            if (depth == 0) {
                out_bytes = bytes;
                int64 dt = q_get_monotonic_us() - start_us;
                out_dt = dt > 0 ? dt : 0;
                start_us = 0;
                bytes = 0;
                return true;
            }
            return false;
        }

        DLLLOCAL void cancel(const void* owner) {
            for (unsigned i = 0; i < depth; ++i) {
                if (owners[i] == owner) {
                    for (unsigned j = i; j + 1 < depth; ++j) {
                        owners[j] = owners[j + 1];
                    }
                    owners[--depth] = nullptr;
                    if (depth == 0) {
                        start_us = 0;
                        bytes = 0;
                    }
                    return;
                }
            }
        }
    };

    //! leaf lock protecting active_connect_op, active_send_op, and active_recv_op
    mutable QoreThreadLock op_scope_m;
    ActiveOpScope active_connect_op;
    ActiveOpScope active_send_op;
    ActiveOpScope active_recv_op;

    // issue #3633: HTTP encoding to assume
    std::string assume_http_encoding = "ISO-8859-1";
    //! the name of the encoding that assume_http_encoding resolved to for the code that set it (qore#6826)
    std::string assume_http_encoding_resolved = "ISO-8859-1";

    // socket buffer for buffered reads
    char rbuf[DEFAULT_SOCKET_BUFSIZE];

    // current buffer size
    size_t buflen = 0,
        bufoffset = 0;

    //! The error of a read that already had data to return; the next read raises it (qore#9962)
    /** The operating system reports an error of the connection, such as a reset by the peer, only once: a later read
        finds the end of the connection, as if the peer had closed it normally.  Protected as @ref buflen.
    */
    struct DeferredRecvError {
        std::string err;
        std::string desc;
        //! the errno; 0 if there is none
        int64 en = 0;
        //! the number of the TLS alert that the peer sent; -1 if there is none
        int64 ssl_alert = -1;
    };
    std::unique_ptr<DeferredRecvError> deferred_recv_error;

    std::atomic<int64> tl_warning_us{0};     // timeout threshold for network action warning in microseconds
    std::atomic<double> tp_warning_bs{0.0};  // throughput warning threshold in B/s
    std::atomic<int64> tp_bytes_sent{0};  // throughput: bytes sent
    std::atomic<int64> tp_bytes_recv{0};  // throughput: bytes received
    std::atomic<int64> tp_us_sent{0};     // throughput: time sending
    std::atomic<int64> tp_us_recv{0};     // throughput: time receiving
    std::atomic<int64> tp_us_min{0};         // throughput: minimum time for transfer to be considered

    //! callback argument for the warning queue
    QoreValue warn_callback_arg{};
    //! argument for the event queue
    QoreValue event_arg{};
    //! True if the fields of a message read are also given at the top level of the hash of the message
    /** Deprecated placement, on by default; the fields are always given under \c "headers" (a header) and
        \c "trailers" (the trailer fields of a chunked body), and a field whose name is a key of the reader
        (qore_http_is_reserved_field_name()) is never given at the top level (qore#6761, qore#6811)
    */
    std::atomic<bool> http_fields_at_top_level{true};
    //! True to keep the socket open on a clean peer read-EOF (plain FIN or TLS close_notify) so a response can still
    //! be written before closing (opt-in for HTTP/1.1 body reads, qore#10277)
    std::atomic<bool> keep_open_on_eof{false};
    //! True when a read kept this socket open on clean peer read-EOF; reset whenever keep_open_on_eof is changed or
    //! when the socket gets a new connection (qore#10277)
    std::atomic<bool> peer_eof_kept_open{false};
    bool del = false,
        http_exp_chunked_body = false,
        //! True while the read of a chunked body has started and has not reached the end of the body
        /** The rest of such a body cannot be told apart from the next message, so no header is read on the
            connection until it is closed (issue 7417)
        */
        http_chunked_body_unfinished = false,
        ssl_accept_all_certs = false,
        ssl_capture_remote_cert = false,
        event_data = false,
        sse_got_cr = false;

    //! Drops one leading byte order mark of a server-sent event stream read with readServerSentEvent()
    SseBomFilter sse_bom;

    //! The decoder of a compressed server-sent event stream, kept across reads; see readServerSentEvent()
    std::unique_ptr<StreamDecoder> sse_decoder;

    //! Sets up the decoder of a server-sent event stream for the given decompression algorithm
    /** An existing decoder for the same algorithm is kept, so that its buffered input and output survive between
        reads of the same stream

        @param alg the decompression algorithm, or nullptr if the stream is not compressed
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int setupSseDecoder(const char* alg, ExceptionSink* xsink) {
        if (!alg) {
            sse_decoder.reset();
            return 0;
        }
        if (sse_decoder && sse_decoder->getAlgorithm() == alg) {
            return 0;
        }
        std::unique_ptr<StreamDecoder> decoder(new StreamDecoder(alg, xsink));
        if (*xsink) {
            return -1;
        }
        sse_decoder = std::move(decoder);
        return 0;
    }
    //! Tracks listen() state for platforms without reliable SO_ACCEPTCONN support.
    bool listening = false;
    int in_op = -1,
        ssl_verify_mode = SSL_VERIFY_NONE;

    //! True if the verification mode was set explicitly with setSslVerifyMode()
    /** A client connection of a socket that does not set the mode follows the process-wide TLS verification mode
        (qore_global_tls_verify_mode, qore#8721); see getClientSslVerifyMode()
    */
    bool ssl_verify_mode_set = false;

    //! The host name that the certificate of the peer of a client connection is verified for, if not the target host
    /** Set by a client whose connection goes to an address other than the host that it verifies, such as the data
        connections of an FTP client, which are verified for the host of the control connection; empty = the target
        host of the connection (client_target)
    */
    std::string ssl_verify_host;

    //! The DER bytes of the certificate pinned for the TLS client connections of the socket; empty = no pin
    /** A client connection with a pin accepts the peer if and only if the leaf certificate of the peer has these
        bytes; no certificate chain and no host name is verified, and the pin takes precedence over the verification
        mode of the socket and the process-wide TLS verification mode (qore#8723)
    */
    std::string ssl_pinned_cert_der;

    //! Configured TCP_USER_TIMEOUT (ms); 0 = unset, applied at connect.
    /** Set via QoreSocket::setUserTimeout.  Re-applied at every successful
        TCP connect by applyTcpUserTimeout() so it survives disconnect/
        reconnect cycles.  Has no effect on UNIX-domain or UDP sockets.
        On platforms without TCP_USER_TIMEOUT (BSD/macOS/Windows) the
        value is stored but no kernel option is set.
    */
    int tcp_user_timeout_ms = 0;

    //! Back-pointer to the outer my_socket_priv's mutex — used by sync I/O
    //! helpers to release the lock during their poll wait phase.
    /** Wired by my_socket_priv's constructor when this qore_socket_private
        is owned by a my_socket_priv.  Null for bare QoreSocket instances
        that are not wrapped in the object layer.  When null, sync helpers
        fall back to holding the (non-existent) lock — no contamination
        concern because there is no outer lock to contend for.

        @since %Qore 3.0
    */
    QoreThreadLock* outer_lock = nullptr;

    //! The destination that the next connection to a proxy is made for; one-shot, see setSandboxProxyTarget()
    std::string sandbox_proxy_target_host;
    std::string sandbox_proxy_target_service;

    //! Where the current connection leads, if an asynchronous connect recorded it; see setConnectedDestinations()
    /** Guarded by @ref connected_destinations_lock, because the I/O thread that makes the connection records it,
        and the protocol of a connection that runs on the socket reads it when the connection becomes ready.
    */
    std::shared_ptr<const QoreConnectionDestinations> connected_destinations;
    //! Guards @ref connected_destinations; a leaf lock: nothing else is locked while it is held
    mutable std::mutex connected_destinations_lock;

    //! Generation counter bumped on every close / fd swap.
    /** Async controller-backed socket operations snapshot and re-verify this
        counter across readiness waits: if it has changed, the fd they were
        operating on has been replaced (via close(), migration, etc.) and any
        captured socket state is stale.  The correct response is to abort the
        operation with SOCKET-CLOSED.

        Mirrors @ref SocketPollOperationBase::getFdGeneration() at the
        socket level rather than the poll-op level.

        Atomic: it is changed with @ref close_m held, and the async I/O controller reads it with the socket's lock
        held instead (its debug fd swap changes it there too).

        @since %Qore 3.0
    */
    std::atomic<uint32_t> fd_generation{0};

    //! True if the descriptor is known to be non-blocking, so set_non_blocking(true) needs no system call
    /** Set when the library creates the descriptor (openUNIX(), openINET()) or makes it non-blocking, cleared when the
        descriptor is closed or replaced: a descriptor that came from elsewhere is checked once.  Atomic: the socket's
        I/O thread and the threads that use the socket read it.
    */
    std::atomic<bool> fd_nonblocking{false};

    //! The async I/O controller route key of the Socket object wrapping this socket, or empty if there is none
    /** The controller runs every operation on a socket on one I/O thread, chosen by the route key (see
        AsyncIoControllerPriv::getThreadIndex()): normally the I/O identity hash of the operation's socket.  A Socket
        object and the lightweight wrappers that C++ socket methods create for controller-backed calls have different
        identity hashes, so the wrappers route with this key instead, keeping all operations on the socket on the
        same I/O thread.

        Set once by the QoreSocketObject constructor, before the socket is used, and never changed.

        @since %Qore 3.0
    */
    std::string async_io_route_key;

    //! The HTTP fast context of the socket: its routes and the extra response headers of the listener
    /** See design/http-server-fast-routes.md.  A listening socket gets its context when its routes or extra headers are
        set (Socket::setHttpFastRoutes(), Socket::setHttpFastExtraHeaders()) or when a socket is accepted from it, and
        the sockets accepted from it (and the QUIC sessions of a UDP listener) share it, so a change reaches the
        connections that are already open.

        @return the context or nullptr if the socket has none

        @since %Qore 3.0
    */
    DLLLOCAL std::shared_ptr<HttpFastContext> getFastContext() const noexcept {
        return fast_ctx.get();
    }

    //! Returns the context with the mutex of the writers, for a thread that is not an I/O thread
    DLLLOCAL std::shared_ptr<HttpFastContext> getFastContextLocked() const {
        return fast_ctx.getLocked();
    }

    //! Returns the context, creating an empty one if there is none
    DLLLOCAL std::shared_ptr<HttpFastContext> getOrCreateFastContext() {
        std::shared_ptr<HttpFastContext> ctx = fast_ctx.getLocked();
        if (ctx) {
            return ctx;
        }
        fast_ctx.update([](const std::shared_ptr<HttpFastContext>& cur) {
            return cur ? cur : std::make_shared<HttpFastContext>();
        });
        return fast_ctx.getLocked();
    }

    //! Makes this socket use the given context (the socket accepted from a listener shares the listener's)
    DLLLOCAL void setFastContext(std::shared_ptr<HttpFastContext> ctx) {
        fast_ctx.set(std::move(ctx));
    }

    //! Returns the routes of the socket, or nullptr (for a thread that is not an I/O thread)
    DLLLOCAL std::shared_ptr<HttpFastRoutes> getFastRoutes() const {
        std::shared_ptr<HttpFastContext> ctx = getFastContextLocked();
        return ctx ? ctx->getLocked().routes : nullptr;
    }

    //! Sets the routes of the socket
    DLLLOCAL void setFastRoutes(std::shared_ptr<HttpFastRoutes> routes) {
        getOrCreateFastContext()->setRoutes(std::move(routes));
    }

private:
    //! the context is published as a whole: the I/O threads read it without a lock
    HttpFastPublished<HttpFastContext> fast_ctx;

public:

    //! Directional ownership for controller-backed raw socket I/O sections.
    /** Bare QoreSocket instances do not have the QoreSocketObject mutex and
        non-blocking flags, but synchronous raw socket methods now delegate to
        the async I/O controller as well.  This per-direction owner prevents two
        callers from interleaving controller-backed receive or send operations on
        the same raw socket while still allowing nested helper calls from the
        owning thread.

        @since %Qore 3.0
    */
    mutable QoreThreadLock async_sequence_m;
    int async_sequence_owner_tid[3] = {-1, -1, -1};
    int async_sequence_count[3] = {0, 0, 0};

#ifdef DEBUG
    //! Debug-only: when true, the next controller wait simulates an fd swap.
    /** Tests set this flag via the debug Socket API to exercise the
        fd_generation re-verification path in AsyncIoController execution.
        The flag is a one-shot: the controller bumps @ref fd_generation and
        clears the flag before entering its wait, so a single invocation
        produces exactly one simulated swap.

        @note DEBUG builds only.  The hook is unconditionally ignored
        in release builds because the member does not exist there.

        @since %Qore 3.0
    */
    bool debug_force_fd_swap_next_wait = false;
#endif

    // issue #3512: the remote certificate captured
    QoreObject* remote_cert = nullptr;

    // issue #3818: verbose certificate verification error info
    QoreStringNode* ssl_err_str = nullptr;

    //! HTTP/2 session for persistent HTTP/2 connections
    /** The session is created during startPollReadHttp2Request() and reused
        for subsequent operations on the same connection.
        Uses shared_ptr for thread-safe atomic reference counting.
    */
    /** The session is set and cleared by the thread that owns the connection and read by others (a close, a poll
        operation), so the reference is held by a @ref H2SessionHolder
    */
    H2SessionHolder h2_session;

    mutable QoreThreadLock h2_session_lock;

    //! Maximum size for chunked HTTP body reads (0 = unlimited)
    /** When set, chunked body readers raise an HTTP-BODY-TOO-LARGE exception
        if the total size of the chunk data received exceeds this limit, also
        when the body is passed to a callback or written to an output stream
        instead of being accumulated.
    */
    std::atomic<int64> max_chunked_body_size{0};

    //! Maximum size in bytes of an HTTP/1.x header section, of a chunked body trailer section and of a chunk size line
    //! (0 = QORE_MAX_HEADER_SIZE)
    /** The readers of these sections raise an HTTP-HEADER-TOO-LARGE exception when a peer sends more, instead of
        keeping the data in memory.  The value is read when the section is read, so that it can change at any time.
    */
    std::atomic<size_t> max_header_size{0};

    //! Returns the maximum size in bytes of an HTTP/1.x header or trailer section
    DLLLOCAL size_t getMaxHeaderSize() const {
        size_t rv = max_header_size.load(std::memory_order_relaxed);
        return rv ? rv : QORE_MAX_HEADER_SIZE;
    }

    //! Maximum size in bytes of a line read until a line terminator (0 = QORE_MAX_LINE_SIZE)
    /** The readers of a line raise a SOCKET-LINE-TOO-LARGE exception when a peer sends more, instead of keeping the
        data in memory.  The value is read when the line is read, so that it can change at any time.
    */
    std::atomic<size_t> max_line_size{0};

    //! Returns the maximum size in bytes of a line read until a line terminator
    DLLLOCAL size_t getMaxLineSize() const {
        size_t rv = max_line_size.load(std::memory_order_relaxed);
        return rv ? rv : QORE_MAX_LINE_SIZE;
    }

    //! Maximum request body size for HTTP/2 streams (0 = unlimited)
    /** Propagated to Http2Session when created; the rest of a request body that exceeds this limit is discarded,
        and the request is answered with an error; the data of an extended CONNECT tunnel that exceeds it resets the
        tunnel with ENHANCE_YOUR_CALM.

        The limit of the socket's HTTP/2 session always has the effect of this value: setting it also sets the
        limit of an existing session, and a new session gets it when it is positive; the session's default of 0 and
        any other value that is not positive both mean no limit.
    */
    std::atomic<int64> max_http2_body_size{0};

    //! The bounds of the HTTP/2 response bodies set before the socket's HTTP/2 session was created (qore#7653)
    /** A server session takes them when it is created; see Http2Session::setInputStreamSendBound().  The values are
        written before h2_send_bound_set is set (released), and read after it is read (acquired)
    */
    std::atomic<bool> h2_send_bound_set{false};
    std::atomic<int64> h2_send_bound_min_rate{0};
    std::atomic<int64> h2_send_bound_window_ms{0};
    std::atomic<int64> h2_send_bound_stall_ms{0};

    //! Maximum size in bytes of an HTTP/2 or HTTP/3 response body received into memory by a client (0 = unlimited)
    /** Set by the HTTP client connection that owns the socket; client sessions read it when response data arrives,
        so that it can change after the session was created.  A response body delivered incrementally to a
        streaming consumer is not limited.
    */
    std::atomic<int64> max_response_body_size{0};

    //! The monotonic time in microseconds when data was last received on the socket; 0 if no data was received
    /** Set by the non-blocking receive poll states, and by HTTP/2 and QUIC sessions when they receive data, so that
        an HTTP client can detect a connection that stopped delivering data (an inactivity timeout)
    */
    std::atomic<int64> last_data_recv_us{0};

    //! Records that data was received on the socket
    DLLLOCAL void markDataReceived() {
        last_data_recv_us.store(q_get_monotonic_us(), std::memory_order_relaxed);
    }

    //! Returns the time in microseconds since data was last received on the socket, or -1 if no data was received
    DLLLOCAL int64 getDataIdleUs() const {
        int64 last = last_data_recv_us.load(std::memory_order_relaxed);
        return last ? q_get_monotonic_us() - last : -1;
    }

    //! The encoding assumed for text HTTP/2 client response bodies whose encoding is not determined otherwise
    /** nullptr means ISO-8859-1; set by the HTTP client connection that owns the socket and read by the session when
        a response is complete; encodings are never freed.  See qore_get_http_body_charset().
    */
    std::atomic<const QoreEncoding*> http_assumed_encoding{nullptr};

    //! If whole text HTTP/2 client response bodies are decoded to strings
    /** Set by the HTTP client connection that owns the socket and read by the session when a response is complete;
        if false, bodies are returned as received, for an owner that decodes them itself or needs their octets
    */
    std::atomic<bool> http_decode_body{true};

    //! Whether to advertise ENABLE_CONNECT_PROTOCOL in HTTP/2 server SETTINGS
    /** When false, the server does not advertise extended CONNECT protocol support
        (RFC 8441), so clients will not attempt WebSocket over HTTP/2 CONNECT.
        Defaults to true.
    */
    bool h2_enable_connect_protocol = true;

    /** When false, the HTTP/3 server sessions of this QUIC socket do not advertise SETTINGS_ENABLE_CONNECT_PROTOCOL
        (RFC 9220), so clients do not send extended CONNECT requests (WebSocket over HTTP/3).  Read when a server
        session is created (QuicSession::createServer()).  Defaults to true.
    */
    std::atomic<bool> h3_enable_connect_protocol{true};

    //! Per-stream callbacks for HTTP/2 client multiplexing
    /** Maps stream_id -> QoreValue callback for response dispatch.
        Used by Http2ClientMultiplexPollOperation to route completed responses
        to the appropriate handler.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, QoreValue> h2_stream_callbacks;
    mutable QoreThreadLock h2_stream_callbacks_lock;

    //! Stream completion callback for HTTP/2 client multiplexing
    /** Called when a stream completes (response received or error).
        Set by Http2ClientMultiplexPollOperation for response routing.
    */
    std::function<void(int32_t, Http2StreamInfo*, ExceptionSink*)> h2_stream_complete_callback;

    //! Connection-ID based datagram dispatcher for QUIC multi-connection support
    /** Routes incoming UDP datagrams to the correct QuicSession based on DCID.
        Used by SocketQuicServerPollOperation for CID-based packet routing.
        Lazily initialized to avoid overhead for non-QUIC sockets.
    */
    std::unique_ptr<QoreDatagramDispatcher> quic_dispatcher;

    //! Get or create the QUIC datagram dispatcher (lazy initialization)
    /** Thread-safe: uses quic_sessions_lock to protect the lazy init.
        Although typically called from the I/O thread (which holds sock->priv->m),
        this lock makes it safe regardless of caller context.

        @note The returned pointer remains valid for the lifetime of the socket
        because quic_dispatcher is only set once (lazy init) and never cleared
        or moved.

        @return the dispatcher, or nullptr if it could not be created (an exception is raised in \a xsink then: no
        memory, or no secret key for its keyed hash, qore#7750)
    */
    DLLLOCAL QoreDatagramDispatcher* getQuicDispatcher(ExceptionSink* xsink) {
        AutoLocker al(quic_sessions_lock);
        if (!quic_dispatcher) {
            if (qore_intern_hash_process_key_check(xsink)) {
                return nullptr;
            }
            try {
                quic_dispatcher = std::make_unique<QoreDatagramDispatcher>();
            } catch (const std::exception& e) {
                xsink->raiseException("QUIC-ERROR", "cannot create the datagram dispatcher of a QUIC socket: %s",
                    e.what());
                return nullptr;
            }
        }
        return quic_dispatcher.get();
    }

    //! Authoritative map of session_id -> QuicSession for multi-connection support.
    /** Multiple QUIC clients can connect to a single UDP socket.
        Each session is identified by a unique session_id.
        Protected by quic_sessions_lock; SocketQuicServerPollOperation::sessions_
        is a single-threaded working copy used only from the I/O thread.
    */
    std::unordered_map<int64_t, std::shared_ptr<QuicSession>> quic_sessions;
    //! Protects @ref quic_sessions; taken after QoreSocketObject::priv->m, never before it
    /** No thread waits for the lock of a session (QuicSession::mtx_) while it holds this lock: code can run with the
        lock of a session held that waits for this lock, such as a registration check of the socket
        (getQuicValuesForCheck(); qore#9742): the session reads the input stream of a module with its lock held.
        Take the sessions out of the map, or references to them, with the lock held, and use them after it.  Only the
        locks of a session's queues are taken with this lock held, under which no code runs.
    */
    mutable QoreThreadLock quic_sessions_lock;

    //! Add a QUIC session to the session map
    DLLLOCAL void addQuicSession(const std::shared_ptr<QuicSession>& session) {
        AutoLocker al(quic_sessions_lock);
        quic_sessions[session->getSessionId()] = session;
    }

    //! Remove a QUIC session from the session map
    DLLLOCAL void removeQuicSession(int64_t session_id) {
        std::shared_ptr<QuicSession> session;
        {
            AutoLocker al(quic_sessions_lock);
            auto i = quic_sessions.find(session_id);
            if (i == quic_sessions.end()) {
                return;
            }
            session = std::move(i->second);
            quic_sessions.erase(i);
        }
        // a thread waiting for the peer's SETTINGS on the dropped session (Socket::waitForQuicSettings()) is woken
        if (session) {
            session->releaseConnectionSlot();
            session->releaseSettingsWaiters();
        }
    }

    //! Get a QUIC session by session ID
    /** Acquires quic_sessions_lock internally; caller may hold priv->m (see @ref quic_sessions_lock)
    */
    DLLLOCAL std::shared_ptr<QuicSession> getQuicSession(int64_t session_id) {
        AutoLocker al(quic_sessions_lock);
        auto it = quic_sessions.find(session_id);
        return it != quic_sessions.end() ? it->second : nullptr;
    }

    //! Get the first QUIC session ID (for client connections with a single session)
    /** @return session ID or 0 if no sessions exist (0 is never a valid session
        ID since IDs start at 1)
        @note Returns an arbitrary session from the unordered_map; used only for
        single-session client sockets where exactly one session exists.
    */
    DLLLOCAL int64_t getFirstQuicSessionId(ExceptionSink* xsink = nullptr) const {
        AutoLocker al(quic_sessions_lock);
        if (quic_sessions.empty()) {
            return 0;
        }
        if (quic_sessions.size() != 1) {
            if (xsink) {
                xsink->raiseException("QUIC-SESSION-ERROR",
                    "getFirstQuicSessionId() is only valid for single-session client sockets; "
                    "this socket has %d sessions", (int)quic_sessions.size());
            }
            return 0;
        }
        return quic_sessions.begin()->first;
    }

    //! Shared server SSL_CTX for QUIC sessions (for session ticket key continuity)
    /** Session tickets are encrypted with the SSL_CTX's ticket key, so all
        sessions for a listener must share one SSL_CTX. This ensures that a
        ticket issued by one session can be decrypted by another, enabling
        QUIC 0-RTT (early data).

        Lazily initialized by getOrCreateQuicServerSslCtx(). Reference-counted
        via SSL_CTX_up_ref()/SSL_CTX_free(); QuicSession holds a reference,
        and this pointer holds the "master" reference. Cleaned up in destructor
        and close_internal() via freeQuicServerSslCtx().
    */
    SSL_CTX* quic_server_ssl_ctx_ = nullptr;
    std::mutex quic_server_ssl_ctx_lock_;  //!< protects lazy init of quic_server_ssl_ctx_

    //! Get or create the shared server SSL_CTX for QUIC
    /** Thread-safe: uses quic_server_ssl_ctx_lock_ internally. Creates the SSL_CTX
        once with TLS 1.3, cert/key, ALPN callback, max_early_data=0xffffffff
        (RFC 9001 §4.6.1), and 2 session tickets.
        @param cert X.509 certificate
        @param pk private key
        @param xsink exception sink
        @return SSL_CTX pointer (owned by this socket), or nullptr on error
    */
    DLLLOCAL SSL_CTX* getOrCreateQuicServerSslCtx(QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
                                                   ExceptionSink* xsink);

    //! Free the shared server SSL_CTX if allocated (thread-safe)
    DLLLOCAL void freeQuicServerSslCtx() {
        std::lock_guard<std::mutex> lock(quic_server_ssl_ctx_lock_);
        if (quic_server_ssl_ctx_) {
            SSL_CTX_free(quic_server_ssl_ctx_);
            quic_server_ssl_ctx_ = nullptr;
        }
    }

    DLLLOCAL qore_socket_private(int n_sock = QORE_INVALID_SOCKET, int n_sfamily = AF_UNSPEC,
            int n_stype = SOCK_STREAM, int n_prot = 0, const QoreEncoding* n_enc = QCS_DEFAULT) :
            sock(n_sock), sfamily(n_sfamily), port(-1), stype(n_stype), sprot(n_prot), enc(n_enc) {
    }

    DLLLOCAL ~qore_socket_private() {
        // also clears the references of the QUIC sessions to the dispatcher, which is destroyed after them
        close_internal();

        // Free the shared server SSL_CTX after all sessions are destroyed
        // (sessions hold their own SSL_CTX_up_ref'd references via SSL_new)
        freeQuicServerSslCtx();

        setSslTrustStore(nullptr);
        setSslCaTrustStore(nullptr, nullptr, nullptr);

        // must be dereferenced and removed before deleting
        assert(!event_queue);
        assert(!warn_queue);
    }

    DLLLOCAL void ref() const {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    //! Close during teardown of the owning object; a pending pollable holds its own reference to this state.
    DLLLOCAL void closeForTeardown(bool sole_owner);
    DLLLOCAL void cleanup(ExceptionSink* xsink, bool sole_owner);

    DLLLOCAL bool isOpen() {
        return sock != QORE_INVALID_SOCKET;
    }

    //! Throws an exception if another thread owns controller-backed I/O in @a direction
    DLLLOCAL int checkAsyncSequenceAllowedForTid(ExceptionSink* xsink, unsigned direction, int tid) const;

    //! Starts a directional controller-backed I/O section for the current thread
    DLLLOCAL int startAsyncSequenceIo(ExceptionSink* xsink, unsigned direction);

    //! Clears a directional controller-backed I/O section for the current thread
    DLLLOCAL void clearAsyncSequenceIo(unsigned direction);

    //! Registers a callback for HTTP/2 stream completion (client multiplexing)
    /** @param stream_id the stream ID to register
        @param callback the callback value (typically a code reference)
    */
    DLLLOCAL void registerH2StreamCallback(int32_t stream_id, const QoreValue& callback) {
        AutoLocker al(h2_stream_callbacks_lock);
        h2_stream_callbacks[stream_id] = callback.refSelf();
    }

    //! Unregisters a callback for HTTP/2 stream completion
    /** @param stream_id the stream ID to unregister
        @param xsink exception sink for dereferencing the callback
    */
    DLLLOCAL void unregisterH2StreamCallback(int32_t stream_id, ExceptionSink* xsink) {
        QoreValue callback;
        {
            AutoLocker al(h2_stream_callbacks_lock);
            auto it = h2_stream_callbacks.find(stream_id);
            if (it != h2_stream_callbacks.end()) {
                callback = it->second;
                h2_stream_callbacks.erase(it);
            }
        }
        if (callback) {
            callback.discard(xsink);
        }
    }

    //! Gets and removes a callback for HTTP/2 stream completion
    /** @param stream_id the stream ID
        @return the callback value (caller takes ownership), or nothing if not found
    */
    DLLLOCAL QoreValue takeH2StreamCallback(int32_t stream_id) {
        AutoLocker al(h2_stream_callbacks_lock);
        auto it = h2_stream_callbacks.find(stream_id);
        if (it != h2_stream_callbacks.end()) {
            QoreValue callback = it->second;
            h2_stream_callbacks.erase(it);
            return callback;
        }
        return QoreValue();
    }

    //! Sets the stream completion callback for HTTP/2 client multiplexing
    DLLLOCAL void setH2StreamCompleteCallback(
            std::function<void(int32_t, Http2StreamInfo*, ExceptionSink*)> callback) {
        h2_stream_complete_callback = std::move(callback);
    }

    //! Clears the stream completion callback
    DLLLOCAL void clearH2StreamCompleteCallback() {
        h2_stream_complete_callback = nullptr;
    }

    //! Returns true if ALPN protocols have been configured
    DLLLOCAL bool hasAlpnProtocols() const {
        return !alpn_protocols.empty();
    }

    DLLLOCAL int close() {
        return close_internal();
    }

    //! Ends a connection being made if the socket has no descriptor; returns false if the socket has one
    /** A connection that is being made (ex: resolving its host) gives the socket no descriptor after this: the
        socket's descriptor generation changes, which the connection checks with @ref close_m held before it gives the
        socket a descriptor (qore#7003).  Nothing else of the socket is changed.

        @return true if the socket had no descriptor, false if it has one, which the caller then closes
    */
    DLLLOCAL bool endConnectIfNoDescriptor() {
        CloseWakes wakes;
        {
            CloseLockHelper cl(*this);
            if (sock != QORE_INVALID_SOCKET) {
                return false;
            }
            ++fd_generation;
            wakes.swap(generation_wakes);
        }
        runCloseWakes(wakes);
        return true;
    }

    //! Shuts down the connection before it is closed, unless it was inherited from the parent process
    /** An inherited connection is not shut down: it is the parent's too (see @ref isInheritedLocked())
    */
    DLLLOCAL void shutdownForClose() {
        bool inherited;
        {
            CloseLockHelper cl(*this);
            inherited = isInheritedLocked();
        }
        if (!inherited) {
            shutdown_direct();
        }
    }

    //! Shuts down the connection for sending and receiving; a TLS connection sends its close_notify alert first
    /** This is what QoreSocket::shutdown() and QoreSocketObject::shutdown() do, in the calling thread, whatever other
        threads do with the socket: the descriptor is shut down with only @ref close_m held, so that it can be neither
        released nor used again meanwhile, and a call in progress in another thread ends, as with
        @ref prepareForClose().  It never waits for the network, for the async I/O controller or for a call in progress
        in another thread, and it is not a cancellation point: a thread that was cancelled can shut its connections
        down, and it still gets the cancellation at its next call that is one.  It can run on an I/O thread, as in
        closeIo().

        The descriptor stays open and the socket's: it must still be closed.

        The shutdown ends the connection for every process that has it; see @ref shutdownForClose() for the shutdown
        that is part of a close.

        @return 0 for success, also if the socket has no descriptor, -1 for an error (see errno)
    */
    DLLLOCAL int shutdown_direct() {
        std::shared_ptr<Http2Session> h2 = getH2SessionForClose();
        if (h2) {
            h2->markClosed();
        }
        int rc = 0;
        {
            CloseLockHelper cl(*this);
            bool is_open = sock != QORE_INVALID_SOCKET;
#ifdef DEBUG
            // closeIo() shuts the connection down before it closes it: the peer would get a FIN before the reset
            is_open = is_open && !dbgAbortiveCloseLocked();
#endif
            if (is_open) {
                sendTlsCloseNotifyLocked();
                rc = ::shutdown(sock, SHUTDOWN_ARG);
            }
        }
        // the bodies of the session's streams are released after the shutdown, with no lock held here, as the release
        // of a body can run code; this takes the lock of the session for a moment, which no thread holds while it
        // waits for the network or for the async I/O controller (see Http2Session::receiveData())
        if (h2) {
            const int error = sock_get_raw_error();
            h2->cleanupStreamInputStreams();
            sock_set_raw_error(error);
        }
        return rc;
    }

    //! Shuts down the sending side of the connection only (a half-close); the peer receives the end of the stream
    /** Data already written is sent before the end of the stream, and data from the peer can still be received.  A
        TLS connection sends its close_notify alert first.

        @return 0 for success, -1 for an error (see errno)
    */
    DLLLOCAL int shutdown_write_direct() {
        CloseLockHelper cl(*this);
        if (sock == QORE_INVALID_SOCKET) {
            return 0;
        }
        sendTlsCloseNotifyLocked();
        return ::shutdown(sock, SHUTDOWN_WR_ARG);
    }

    //! Sends the close_notify alert of the TLS connection, if any, before the write side of the connection is closed
    /** RFC 8446 section 6.1: each party must send a close_notify alert before closing its write side of the
        connection, or the peer sees the end of the stream as a truncation.  The alert is sent once, with one
        non-blocking attempt, and the peer's close_notify is not awaited (which section 6.1 does not require); it is
        sent only if no other thread uses the TLS connection: the calls of an SSL object must not run concurrently,
        and an I/O call in progress on another thread is cancelled by the TCP shutdown that follows, without the
        alert.  @ref close_m must be held: other threads take their references to the TLS connection with it held, so
        none can start a TLS call while the alert is sent.
    */
    DLLLOCAL void sendTlsCloseNotifyLocked() {
        assert(sock != QORE_INVALID_SOCKET);
        SSLSocketHelper* s = ssl.load(std::memory_order_relaxed);
        if (s && s->onlySocketReference()) {
            s->sendCloseNotify(sock);
        }
    }

    //! Returns the HTTP/2 session to mark closed; the reference is read under @ref close_m
    DLLLOCAL std::shared_ptr<Http2Session> getH2SessionForClose() {
        CloseLockHelper cl(*this);
        return h2_session;
    }

    //! Returns true if this process has closed the socket or has started to close it (see prepareForClose())
    DLLLOCAL bool isLocalClose() {
        return !isOpen() || pre_close_interrupt_fired.load(std::memory_order_acquire);
    }

    //! Interrupts any in-flight sync I/O on this socket without taking the
    //! outer mutex.
    /** Must be called by the outer @c QoreSocketObject::close() BEFORE it
        acquires @c priv->m.  Without this pre-step, a deadlock arises
        when another thread is holding @c priv->m and is itself blocked in a
        <tt>::poll</tt> / @c SSL_read / @c SSL_write on this fd — that thread
        cannot release its mutex until the I/O returns, which in turn
        requires the fd to be closed or shut down.  The close path is the
        caller responsible for that shutdown, but it's stuck waiting for the
        same mutex.  @c Http2Session::m is not held in such a wait: the
        session receives without it, and it sends with it but never waits for
        the network then.  See @c grpc-shutdown-deadlock.md for the history.

        Two actions, both safe to perform concurrently with any other
        thread's in-flight I/O:

          1. Mark the @ref Http2Session (if any) as closed via
             @ref Http2Session::markClosed.  Loops in
             @c receiveData and stream-completion waits check
             @ref Http2Session::isSessionClosed and return promptly.

          2. Issue <tt>::shutdown(fd</tt>, SHUT_RDWR) on the raw fd.  The
             kernel returns any pending blocking @c recv / @c send with
             EPIPE / ECONNRESET, making @c isSocketDataAvailable /
             @c asyncIoWait return.  The fd is read and shut down under
             @ref close_m, which a concurrent close holds while it releases
             the fd, so the shutdown can never reach a descriptor number
             that the system has already given to another socket.
             @ref close_m is never held during blocking I/O, so waiting for
             it cannot deadlock with the thread blocked in I/O.

        A descriptor inherited from the parent process is not shut down, as the connection is the parent's too (see
        @ref isInheritedLocked()): the waits of this process for it are ended by the wakes of the close.

        Idempotent: @ref pre_close_interrupt_fired ensures at most one
        thread actually issues the shutdown/mark-closed side effects even
        if multiple concurrent @c close() calls arrive.

        @since %Qore 3.0
    */
    DLLLOCAL void prepareForClose() {
        bool expected = false;
        if (!pre_close_interrupt_fired.compare_exchange_strong(
                expected, true,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            return;  // another concurrent close already did the interrupt
        }
        // Wake H2 sync consumers (receiveData's retry loops and
        // isStreamComplete).
        if (std::shared_ptr<Http2Session> h2 = getH2SessionForClose()) {
            h2->markClosed();
        }
        // Shut down the raw fd to unblock any ::poll / SSL_read /
        // SSL_write currently in flight on this socket; if a racing close
        // has already released the fd, there is nothing to shut down.  A TLS
        // connection that no call is using sends its close_notify alert first.
#ifdef DEBUG
        bool shut = false;
#endif
        {
            CloseLockHelper cl(*this);
            if (sock == QORE_INVALID_SOCKET) {
                return;
            }
            // the shutdown is the start of the close: the descriptor generation changes with it, so that a connection
            // that sees its effect on the descriptor (a connection attempt that reads the shutdown's error) sees the
            // socket closed, and fails as closed, not with the error that the shutdown caused; the close changes it
            // again when it gives the descriptor up.  Nothing takes a changed generation for a released descriptor:
            // the descriptor stays the socket's, open, until the close
            ++fd_generation;
#ifdef DEBUG
            if (dbgAbortiveCloseLocked()) {
                return;
            }
#endif
            if (!isInheritedLocked()) {
                sendTlsCloseNotifyLocked();
                ::shutdown(sock, SHUTDOWN_ARG);
#ifdef DEBUG
                shut = true;
#endif
            }
        }
#ifdef DEBUG
        // a test holds the close here, after the shutdown and before the close, without the close lock
        if (shut) {
            if (void (*hook)(qore_socket_private*) = qore_dbg_after_pre_close_shutdown.load(std::memory_order_acquire)) {
                hook(this);
            }
        }
#endif
    }

    //! Closes the descriptor and resets the connection state; does nothing if the descriptor is already released
    DLLLOCAL int close_and_reset() {
        int rc = 0;
        CloseWakes wakes;
        {
            CloseLockHelper cl(*this);
            wakes.swap(generation_wakes);
            if (sock == QORE_INVALID_SOCKET) {
                ++fd_generation;
            } else {
                rc = close_and_reset_locked();
            }
        }
        runCloseWakes(wakes);
        runPendingCloseWakes();
        return rc;
    }

    //! Replaces the open descriptor with another one, as for a QUIC connection migration
    /** @param old_fd the descriptor that the caller read from the socket
        @param new_fd the descriptor that replaces it
        @param close_old set to true if the caller must close @a old_fd, false if the last I/O call or event loop
        registration that still uses it closes it (see DescriptorHold)

        @param adopt the owned descriptor of @a new_fd, if any (see setDescriptor()), which is reset
        @param hold set to a hold of @a new_fd when the socket adopts @a adopt (see setDescriptor())
        @param old_generation the @ref fd_generation that the caller read with @a old_fd (getDescriptorGeneration()),
        if any: the descriptor is then replaced only if the socket still has that descriptor, not only its number
        (qore#7003)
        @param new_generation set to the @ref fd_generation of @a new_fd when it is replaced, read with @ref close_m
        held

        @return true if @a old_fd was replaced by @a new_fd; false if the socket no longer has @a old_fd, because a
        concurrent close released it, in which case the caller keeps @a new_fd and must not close @a old_fd
    */
    DLLLOCAL bool replaceDescriptor(int old_fd, int new_fd, bool& close_old,
            std::shared_ptr<SharedDescriptor>* adopt = nullptr, std::shared_ptr<SharedDescriptor>* hold = nullptr,
            const uint32_t* old_generation = nullptr, uint32_t* new_generation = nullptr) {
        CloseLockHelper cl(*this);
        if (sock != old_fd || old_fd == QORE_INVALID_SOCKET || (old_generation && fd_generation != *old_generation)) {
            return false;
        }
        sock = new_fd;
        sock_fork_generation = qore_fork_get_generation();
        // the caller closes the old descriptor, unless a use of it closes it when it ends with it
        close_old = true;
        if (shared_fd && shared_fd->fd == old_fd && shared_fd.use_count() > 1
            && shared_fd->fork_generation == qore_fork_get_generation()) {
            // the close wakes of the replaced descriptor's registration holds are not run: the replacement is made
            // in a step of the operation that has the registration (a connection that takes another attempt's
            // descriptor, a QUIC migration), which updates its registration after the step (harmless)
            shared_fd->close_on_release = true;
            close_old = false;
        }
        shared_fd.reset();
        // an owned descriptor that becomes the socket's is taken over under close_m, so its holds count as uses
        if (adopt && *adopt) {
            shared_fd = qore_owned_descriptor_adopt(*adopt);
            if (hold) {
                *hold = shared_fd;
                shared_fd->attempt_hold = true;
            }
        }
        // any sync I/O helper mid-wait returns QSE_NOT_OPEN instead of using the old descriptor
        ++fd_generation;
        if (new_generation) {
            *new_generation = fd_generation;
        }
        fd_nonblocking.store(false, std::memory_order_relaxed);
        return true;
    }

    //! Returns the socket's descriptor and its @ref fd_generation, read together with @ref close_m held
    /** For replaceDescriptor(): a descriptor that the socket was given after the caller's read has another
        generation, also when its number is the same
    */
    DLLLOCAL int getDescriptorGeneration(uint32_t& generation) {
        CloseLockHelper cl(*this);
        generation = fd_generation;
        return sock;
    }

    //! Makes an owned descriptor the descriptor of the socket, which has none
    /** Used by happy eyeballs (SocketConnectInetHappyEyeballsPollState) for the connection attempt that becomes the
        socket's descriptor: the socket closes it from now on, and the holds of the event loops that have it
        registered as an extra fd count as uses of it (see @ref shared_fd).

        @param fd the descriptor
        @param adopt the owned descriptor (see qore_owned_descriptor_create()), which is reset
        @param nonblocking true if the descriptor is non-blocking (created with create_nonblocking_socket())
        @param hold set to a hold of the adopted descriptor, taken with @ref close_m held, if @a adopt is set: while
        the caller has it, a close of the socket makes the descriptor inert, keeping its number, and the release of
        the last reference closes it (see close_and_reset_locked()), so the number cannot be given to another
        descriptor while the caller has it; the caller never closes the descriptor itself, and releases the hold
        with releaseAttemptHold()
        @param new_generation set to the @ref fd_generation of @a fd, read with @ref close_m held
    */
    DLLLOCAL void setDescriptor(int fd, std::shared_ptr<SharedDescriptor>& adopt, bool nonblocking,
            std::shared_ptr<SharedDescriptor>* hold = nullptr, uint32_t* new_generation = nullptr) {
        CloseLockHelper cl(*this);
        setDescriptorLocked(fd, adopt, nonblocking, hold, new_generation);
    }

    //! Makes an owned descriptor the descriptor of the socket only if the socket has had no other descriptor since
    //! the caller read its generation
    /** As setDescriptor(); a close of the socket, or a descriptor given to it, after the caller's read changes its
        @ref fd_generation: the socket then does not take @a fd, which the caller still owns (qore#7003)

        @param expected_generation the @ref fd_generation that the caller read (getDescriptorGeneration(), or the
        @a new_generation of its last setDescriptor() or replaceDescriptor())

        @return true if the socket took @a fd over
    */
    DLLLOCAL bool setDescriptorIfGeneration(uint32_t expected_generation, int fd,
            std::shared_ptr<SharedDescriptor>& adopt, bool nonblocking, std::shared_ptr<SharedDescriptor>* hold = nullptr,
            uint32_t* new_generation = nullptr) {
        CloseLockHelper cl(*this);
        if (sock != QORE_INVALID_SOCKET || fd_generation != expected_generation) {
            return false;
        }
        setDescriptorLocked(fd, adopt, nonblocking, hold, new_generation);
        return true;
    }

    //! Makes an owned descriptor the descriptor of the socket; @ref close_m must be held
    DLLLOCAL void setDescriptorLocked(int fd, std::shared_ptr<SharedDescriptor>& adopt, bool nonblocking,
            std::shared_ptr<SharedDescriptor>* hold, uint32_t* new_generation) {
        sock = fd;
        sock_fork_generation = qore_fork_get_generation();
        shared_fd = adopt ? qore_owned_descriptor_adopt(adopt) : nullptr;
        if (hold && shared_fd) {
            *hold = shared_fd;
            shared_fd->attempt_hold = true;
        }
        ++fd_generation;
        if (new_generation) {
            *new_generation = fd_generation;
        }
        fd_nonblocking.store(nonblocking, std::memory_order_relaxed);
    }

    //! Makes a connected UDP descriptor, an owned descriptor, the descriptor of the socket, which has none
    /** Used by the address family race of a QUIC client connection (SocketQuicClientPollOperation) for the
        connection attempt that wins: the socket is then as if it had been bound to the wildcard address of the family
        and connected

        @param fd the descriptor, which is non-blocking
        @param adopt the owned descriptor (see qore_owned_descriptor_create()), which is reset
        @param family the address family of the descriptor
    */
    DLLLOCAL void adoptDatagramDescriptor(int fd, std::shared_ptr<SharedDescriptor>& adopt, int family) {
        assert(sock == QORE_INVALID_SOCKET);
        setDescriptor(fd, adopt, true);
        resetCloseInterrupt();
        sfamily = family;
        stype = SOCK_DGRAM;
        sprot = 0;
        port = -1;
        listening = false;
    }

    //! Closes a socket descriptor that is not the socket's own descriptor
    DLLLOCAL static void closeDescriptor(int fd) {
        while (true) {
#ifdef _Q_WINDOWS
            int rc = ::closesocket(fd);
#else
            int rc = ::close(fd);
#endif
            if (!rc || sock_get_error() != EINTR) {
                break;
            }
        }
    }

    //! Replaces the sockets that hold the bound port on other address families; see @ref bind_reservations
    DLLLOCAL void setBindReservations(std::vector<int>&& fds) {
        closeBindReservations();
        bind_reservations = std::move(fds);
    }

    //! Closes the sockets that hold the bound port on other address families; see @ref bind_reservations
    DLLLOCAL void closeBindReservations() {
        for (int fd : bind_reservations) {
            closeDescriptor(fd);
        }
        bind_reservations.clear();
    }

#ifndef _Q_WINDOWS
    //! Replaces the descriptor with an inert one that keeps its number: a socket that is not connected
    /** The connection of the descriptor, also one that is being established, is closed when no system call uses it
        any more; I/O on the number fails as on a socket that is not connected.  Nothing happens if no inert socket
        can be made: the descriptor is then only shut down.
    */
    DLLLOCAL static bool makeInertLocked(int fd) {
        int inert;
#ifdef DEBUG
        if (qore_dbg_inert_socket_fails.load(std::memory_order_relaxed)) {
            inert = -1;
            errno = EMFILE;
        } else
#endif
        inert = qore_socket_cloexec_internal(AF_UNIX, SOCK_STREAM, 0);
        if (inert < 0) {
            inertFallback(fd, "no inert socket");
            return false;
        }
        // the number keeps the close-on-exec flag of the socket's descriptors, which dup2() clears: set again without
        // a window in which a program that another thread starts inherits it (qore#8844)
        int rc;
#ifdef DEBUG
        if (qore_dbg_inert_dup_fails.load(std::memory_order_relaxed)) {
            // as if the number could not be taken: nothing is replaced
            rc = -1;
            errno = EBADF;
        } else
#endif
        rc = qore_dup2_cloexec(inert, fd);
        if (rc < 0) {
            int err = errno;
            ::close(inert);
            errno = err;
            inertFallback(fd, "the inert socket cannot take the number");
            return false;
        }
        ::close(inert);
        return true;
    }

    //! The descriptor could not be made inert: the caller shuts it down, and the attempt's hold still keeps its number
    DLLLOCAL static void inertFallback(int fd, const char* why) {
#ifdef DEBUG
        qore_dbg_inert_socket_fallbacks.fetch_add(1, std::memory_order_relaxed);
        printd(1, "qore_socket_private::makeInertLocked() fd %d: %s: %s; the descriptor is only shut down\n", fd, why,
            strerror(errno));
#endif
    }
#endif

    //! Releases the hold that a connection attempt took of the descriptor that the socket adopted from it
    /** Taken with setDescriptor() or replaceDescriptor(); released with @ref close_m held, so a close of the socket
        either sees the attempt's hold and makes the descriptor inert, or does not and closes it itself, and the
        release closes it if the socket has closed it while the attempt held it

        @param hold the hold, which is reset; nothing happens if it is null
    */
    DLLLOCAL void releaseAttemptHold(std::shared_ptr<SharedDescriptor>& hold) {
        if (!hold) {
            return;
        }
        CloseLockHelper cl(*this);
        hold->attempt_hold = false;
        hold.reset();
    }

    //! Closes the descriptor and resets the connection state; @ref close_m must be held
    /** If an I/O call uses the descriptor, the last I/O call using it closes it; see @ref SharedDescriptor.  If a
        connection attempt holds it, the descriptor is made inert first (see makeInertLocked()), as is one that threads
        of the parent process used when it called fork(): their uses are never released in this process
    */
    DLLLOCAL int close_and_reset_locked() {
        assert(sock != QORE_INVALID_SOCKET);
        closeBindReservations();
        int rc = 0;
        if (shared_fd && shared_fd->fd == sock && shared_fd.use_count() > 1) {
            shared_fd->close_on_release = true;
            // the async I/O registrations of the descriptor are woken once the close lock is released: an inert
            // descriptor (below) replaces the one registered, which the event loop drops without an event (qore#7003);
            // the descriptor's wakes run once, as it is given up once (a hold that sets a wake later runs it at once)
            if (pending_close_wakes.empty()) {
                pending_close_wakes.swap(shared_fd->close_wakes);
            } else {
                try {
                    pending_close_wakes.insert(pending_close_wakes.end(), shared_fd->close_wakes.begin(),
                        shared_fd->close_wakes.end());
                } catch (...) {
                    // no memory: the close goes on, its registrations are not woken (an exception may not leave a
                    // close, which a destructor can make)
                }
            }
#ifndef _Q_WINDOWS
            // a connection attempt in progress holds the descriptor (qore#6962): the shutdown does not stop a
            // connection that is being established, so the connection is closed now and the number is kept by an
            // inert descriptor until the attempt releases it
            if ((shared_fd->attempt_hold || shared_fd->fork_generation != qore_fork_get_generation())
                && !makeInertLocked(sock) && !isInheritedLocked()) {
                // no inert socket: the connection being established is at least shut down, whichever close path
                // this is (close_internal() shuts it down before, close_and_reset() does not)
                ::shutdown(sock, SHUTDOWN_ARG);
            }
#endif
        } else {
            while (true) {
#ifdef _Q_WINDOWS
                rc = ::closesocket(sock);
#else
                rc = ::close(sock);
#endif
                // try again if close was interrupted by a signal
                if (!rc || sock_get_error() != EINTR) {
                    break;
                }
            }
            //printd(5, "qore_socket_private::close_and_reset(this: %p) close(%d) returned %d\n", this, sock, rc);
#ifdef DEBUG
            if (dbg_after_fd_release) {
                dbg_after_fd_release();
            }
#endif
        }
        shared_fd.reset();
#if defined(DEBUG) && !defined(_Q_WINDOWS)
        // the descriptor is closed now or by its last use
        qore_socket_dbg_errno_after_connect_close();
#endif
        sock = QORE_INVALID_SOCKET;
        // Bump fd_generation so any sync I/O helper currently in its
        // poll-wait phase (with outer_lock released) sees the generation
        // change on re-acquire and returns QSE_NOT_OPEN instead of
        // retrying on a dead fd.
        ++fd_generation;
        fd_nonblocking.store(false, std::memory_order_relaxed);
        resetRecvTextEncoding();
        if (buflen) {
            buflen = 0;
        }
        if (bufoffset) {
            bufoffset = 0;
        }
        deferred_recv_error.reset();
        if (del) {
            del = false;
        }
        if (port != -1) {
            port = -1;
        }
        if (in_op >= 0) {
            in_op = -1;
        }
        if (http_exp_chunked_body) {
            http_exp_chunked_body = false;
        }
        if (http_chunked_body_unfinished) {
            http_chunked_body_unfinished = false;
        }
        if (sse_got_cr) {
            sse_got_cr = false;
        }
        sse_bom.reset();
        sse_decoder.reset();
        listening = false;
        sfamily = AF_UNSPEC;
        stype = SOCK_STREAM;
        sprot = 0;
        // issue #3053: clear hostname for SNI
        client_target.clear();
        // the next connection records its own destinations
        setConnectedDestinations(nullptr);
        return rc;
    }

    DLLLOCAL int close_internal() {
        //printd(5, "qore_socket_private::close_internal(this: %p) sock: %d\n", this, sock);
        // Concurrent callers are expected (see close_m).  The state that is released here is detached under its lock
        // and released after the lock is unlocked, because releasing it can run code, such as a destructor, that
        // closes this socket again.

        // QUIC sessions and HTTP/2 stream callbacks are released before the descriptor is closed; clear dispatcher
        // references before the sessions go away to avoid dangling pointers, but after quic_sessions_lock, as this
        // waits for the lock of a session (see there); the dispatcher lives as long as this object
        {
            std::unordered_map<int64_t, std::shared_ptr<QuicSession>> old_quic_sessions;
            {
                AutoLocker al(quic_sessions_lock);
                old_quic_sessions.swap(quic_sessions);
            }
            for (auto& [id, session] : old_quic_sessions) {
                session->clearDispatcher();
            }
            // a thread waiting for the peer's SETTINGS (Socket::waitForQuicSettings()) is woken by the close;
            // release half-read body InputStream thread assignments immediately so a foreign shared_ptr
            // cannot keep them assigned to the I/O thread past socket close (qore#9115)
            for (auto& [id, session] : old_quic_sessions) {
                // the server ends the request bodies that are still being read, not the client or the connection;
                // shutdownStreamReads() leaves those that have ended
                if (session->isServer()) {
                    session->shutdownStreamReads();
                }
                session->markClosed();
                session->releaseConnectionSlot();
                session->cleanupStreamInputStreams();
                session->releaseSettingsWaiters();
            }
        }
        // Free shared server SSL_CTX after all sessions are released
        freeQuicServerSslCtx();
        // Clear HTTP/2 client multiplexing state
        {
            std::unordered_map<int32_t, QoreValue> old_h2_stream_callbacks;
            {
                AutoLocker al(h2_stream_callbacks_lock);
                old_h2_stream_callbacks.swap(h2_stream_callbacks);
            }
            for (auto& it : old_h2_stream_callbacks) {
                it.second.discard(nullptr);
            }
        }

        QoreStringNode* old_ssl_err_str;
        QoreObject* old_remote_cert;
        std::shared_ptr<Http2Session> old_h2_session;
        CloseWakes wakes;
        std::function<void(int32_t, Http2StreamInfo*, ExceptionSink*)> old_h2_stream_complete_callback;
        int rc = 0;
        // true if the CHANNEL_CLOSED event could not be built (std::bad_alloc): the failure is raised once the close
        // is complete, so that the close leaves nothing to release (qore#8772)
        bool close_event_failed = false;
        {
            CloseLockHelper cl(*this);
            old_ssl_err_str = ssl_err_str;
            ssl_err_str = nullptr;
            old_remote_cert = remote_cert;
            remote_cert = nullptr;
            old_h2_session = h2_session.take();
            wakes.swap(generation_wakes);
            old_h2_stream_complete_callback.swap(h2_stream_complete_callback);

            if (sock >= 0) {
                // A TLS connection that no other thread uses sends its close_notify alert before the write side
                // is closed (RFC 8446 section 6.1).  SSL_shutdown() only if no other thread holds the connection:
                // the calls of an SSL object must not run concurrently, and a concurrent SSL_read() or SSL_write()
                // colliding with SSL_shutdown() corrupts the cipher context (SIGSEGV inside EVP_CIPHER_get_mode /
                // EVP_CIPHER_CTX_get0_cipher under H2 teardown load, CI jobs 170545, 170659).  The other threads
                // take their references with this lock held, so none can start an SSL call while it runs.  A
                // connection that another thread uses is closed without the alert, which could not be sent then.
#ifdef DEBUG
                if (!dbgAbortiveCloseLocked())
#endif
                // a connection inherited from the parent process is the parent's too: only the descriptor is closed
                if (!isInheritedLocked()) {
                    sendTlsCloseNotifyLocked();

                    // Cancel any in-flight I/O on this socket: a TCP-level shutdown(SHUT_RDWR) makes an I/O call in
                    // progress on another thread fail and return.  It does not wait for that call to return, so the
                    // call can still be using the descriptor and the TLS connection: both are released by the call's
                    // IoUseHelper when it is still in progress (see SharedDescriptor and getSsl()).
                    //
                    // Ignore errors from the shutdown syscall: already-shutdown sockets
                    // return ENOTCONN, and we only need best-effort cancellation here.
                    ::shutdown(sock, SHUTDOWN_ARG);
                }

                // release the TLS connection, if any; releasing it runs no Qore code
                if (SSLSocketHelper* old_ssl = ssl.load(std::memory_order_relaxed)) {
                    ssl.store(nullptr, std::memory_order_relaxed);
                    advanceTlsStateGen();
                    old_ssl->deref();
                }

                if (!socketname.empty()) {
                    // the file of an inherited socket belongs to the process that bound it
                    if (del && !isInheritedLocked()) {
                        if (socket_dirfd >= 0) {
                            unlinkat(socket_dirfd, socket_leaf.c_str(), 0);
                        } else {
                            unlink(socketname.c_str());
                        }
                    }
                    socketname.clear();
                }
                if (socket_dirfd >= 0) {
                    ::close(socket_dirfd);
                    socket_dirfd = -1;
                    socket_leaf.clear();
                }
                // posted under the lock, so that it comes before the events of a connection made after this close
                try {
                    do_close_event();
                } catch (const std::bad_alloc&) {
                    close_event_failed = true;
                }
                // issue #3558: increment the connection sequence here. so the connection sequence is different as
                // soon as it's closed
                ++connection_id;

                rc = close_and_reset_locked();
            } else {
                ++fd_generation;
                // the directory of a socket file whose descriptor was given up without this close (qore#7518)
                if (socket_dirfd >= 0) {
                    ::close(socket_dirfd);
                    socket_dirfd = -1;
                    socket_leaf.clear();
                }
            }
        }

        // the records of the session's WebSocket streams outlive it: h2_session kept them when it was taken (#6077,
        // qore#8476).  Release half-read body InputStream thread assignments now rather than relying on
        // ~Http2Session() so a foreign shared_ptr (e.g. a poll operation or in-flight io_uring completion) cannot
        // leave them assigned to the I/O thread past socket close (qore#9115).
        if (old_h2_session) {
            old_h2_session->markClosed();
            old_h2_session->cleanupStreamInputStreams();
            old_h2_session.reset();
        }
        old_h2_stream_complete_callback = nullptr;
        if (old_remote_cert) {
            old_remote_cert->deref(nullptr);
        }
        if (old_ssl_err_str) {
            old_ssl_err_str->deref();
        }
        // the async I/O registrations of a descriptor given up while it was held (see close_and_reset_locked())
        runCloseWakes(wakes);
        runPendingCloseWakes();
        if (close_event_failed) {
            throw std::bad_alloc();
        }
        return rc;
    }

    DLLLOCAL void setAssumedEncoding(const char* str) {
        if (!str || !*str) {
            assume_http_encoding = assume_http_encoding_resolved = "ISO-8859-1";
            return;
        }
        // the name is kept as given; the encoding is resolved by the code that sets it, which can be code that is not
        // trusted, not by the code that uses it later (qore#6826)
        assume_http_encoding = str;
        assume_http_encoding_resolved = QEM.findCreate(str)->getCode();
    }

    //! returns the assumed encoding as it was set
    DLLLOCAL const char* getAssumedEncoding() const {
        return assume_http_encoding.c_str();
    }

    //! returns the name of the encoding that the assumed encoding resolved to when it was set
    DLLLOCAL const char* getAssumedEncodingResolved() const {
        return assume_http_encoding_resolved.c_str();
    }

    DLLLOCAL int getSendTimeout() const {
        struct timeval tv;

#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
        // on HPUX 64-bit the OS defines socklen_t to be 8 bytes
        // but the library expects a 32-bit value
        int size = sizeof(struct timeval);
#else
        socklen_t size = sizeof(struct timeval);
#endif

        if (getsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (GETSOCKOPT_ARG_4)&tv, (socklen_t *)&size))
            return -1;

        return tv.tv_sec * 1000 + tv.tv_usec / 1000;
    }

    DLLLOCAL int getRecvTimeout() const {
        struct timeval tv;

#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
        // on HPUX 64-bit the OS defines socklen_t to be 8 bytes
        // but the library expects a 32-bit value
        int size = sizeof(struct timeval);
#else
        socklen_t size = sizeof(struct timeval);
#endif

        if (getsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (GETSOCKOPT_ARG_4)&tv, (socklen_t *)&size))
            return -1;

        return tv.tv_sec * 1000 + tv.tv_usec / 1000;
    }

    DLLLOCAL int getPort() {
        // if we don't need to find out what port we are, then return current value
        if (sock == QORE_INVALID_SOCKET || (sfamily != AF_INET && sfamily != AF_INET6) || port > 0)
            return port;

        // otherwise find out what port we're connected to
        struct sockaddr_storage addr;
#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
        // on HPUX 64-bit the OS defines socklen_t to be 8 bytes, but the library expects a 32-bit value
        int size = sizeof addr;
#else
        socklen_t size = sizeof addr;
#endif

        if (getsockname(sock, (struct sockaddr *)&addr, (socklen_t *)&size) < 0)
            return -1;

        port = q_get_port_from_addr((const struct sockaddr *)&addr);
        return port;
    }

    DLLLOCAL static void do_header(const char* key, QoreString& hdr, const QoreValue& v) {
        switch (v.getType()) {
            case NT_STRING:
            {
                QoreStringValueHelper str(v);
                hdr.sprintf("%s: %s\r\n", key, str->c_str());
                break;
            }
            case NT_INT:
                hdr.sprintf("%s: " QLLD "\r\n", key, v.getAsBigInt());
                break;
            case NT_FLOAT: {
                hdr.sprintf("%s: ", key);
                size_t offset = hdr.size();
                q_concat_float_printf(hdr, "%f", v.getAsFloat());
                // issue 1556: external modules that call setlocale() can change
                // the decimal point character used here from '.' to ','
                // only search the double added, QoreString::sprintf() concatenates
                q_fix_decimal(&hdr, offset);
                // the line end follows the fixed value: the ".0" of a NaN or an infinity is part of the value
                // (qore#8393)
                hdr.concat("\r\n");
                break;
            }
            case NT_NUMBER:
                hdr.sprintf("%s: ", key);
                v.get<const QoreNumberNode>()->toString(hdr);
                hdr.concat("\r\n");
                break;
            case NT_BOOLEAN:
                hdr.sprintf("%s: %d\r\n", key, (int)v.getAsBool());
                break;
        }
    }

    //! Returns true if a Content-Type value has the media type text/event-stream
    /** The media type is compared case-insensitively and its parameters are ignored (RFC 9110 section 8.3.1);
        nothing is allocated, as this runs for every response without a message body.
    */
    DLLLOCAL static bool is_event_stream_media_type(const char* ct) {
        static constexpr const char event_stream[] = "text/event-stream";
        static constexpr size_t event_stream_len = sizeof(event_stream) - 1;
        while (*ct == ' ' || *ct == '\t') {
            ++ct;
        }
        if (qore_ascii_strncasecmp(ct, event_stream, event_stream_len)) {
            return false;
        }
        ct += event_stream_len;
        while (*ct == ' ' || *ct == '\t') {
            ++ct;
        }
        return !*ct || *ct == ';';
    }

    // issue #3879: must add Content-Length in responses if not present, even if there is no message body
    /** see https://www.w3.org/Protocols/rfc2616/rfc2616-sec9.html
    */
    DLLLOCAL static void do_headers(QoreString& hdr, const QoreHashNode* headers, size_t size, bool addsize = true,
            bool add_chunked = false) {
        // RFC-2616 4.4 (http://tools.ietf.org/html/rfc2616#section-4.4)
        // add Content-Length: 0 to headers for responses without a body where there is no transfer-encoding
        if (headers) {
            ConstHashIterator hi(headers);

            while (hi.next()) {
                const QoreValue v = hi.get();
                const char* key = hi.getKey();
                if (!size && (addsize || add_chunked)) {
                    if (!qore_ascii_strcasecmp(key, "transfer-encoding")) {
                        addsize = false;
                        add_chunked = false;
                    } else if (!qore_ascii_strcasecmp(key, "content-type")
                        && (v.getType() == NT_STRING)) {
                        QoreStringValueHelper str(v);
                        // an event stream is delimited by the end of the connection; the media type is compared
                        // case-insensitively and without its parameters (RFC 9110 section 8.3.1), so that
                        // "text/event-stream;charset=utf-8" does not get a Content-Length of 0 (qore#5758)
                        if (is_event_stream_media_type(str->c_str())) {
                            addsize = false;
                        }
                    }
                }
                if ((addsize || size) && !qore_ascii_strcasecmp(key, "content-length")) {
                    // ignore Content-Length given manually
                    continue;
                }
                if (v.getType() == NT_LIST) {
                    ConstListIterator li(v.get<const QoreListNode>());
                    while (li.next())
                        do_header(key, hdr, li.getValue());
                } else
                    do_header(key, hdr, v);
            }
        }
        // add data and content-length header if necessary
        if (size || addsize) {
            hdr.sprintf("Content-Length: %zu\r\n", size);
            //printd(5, "qore_socket_private::do_headers() added Content-Length: %zu\n", size);
        }
        // add Transfer-Encoding: chunked for send_callback/input_stream responses (HTTP/1.x only)
        if (add_chunked) {
            hdr.concat("Transfer-Encoding: chunked\r\n");
        }

        hdr.concat("\r\n");
    }

    //! Puts the socket in the listening state
    /** @param backlog the length of the queue of pending connections
        @param xsink if given, a cancellation point; see qore_socket_listen_unshadowed()
    */
    DLLLOCAL int listen(int backlog = 20, ExceptionSink* xsink = nullptr) {
        if (sock == QORE_INVALID_SOCKET)
            return QSE_NOT_OPEN;
        if (in_op >= 0)
            return QSE_IN_OP;
#ifdef _Q_WINDOWS
        if (::listen(sock, backlog)) {
            // set errno
            sock_get_error();
            return -1;
        }
        listening = true;
        return 0;
#else
        int rc = qore_socket_listen_unshadowed(sock, backlog, xsink);
        if (!rc) {
            listening = true;
        }
        return rc;
#endif
    }

    //! returns true if a failed accept() with error \a err consumed a connection that failed, for example one that
    //! its peer reset or aborted while it was queued
    /** The listening socket is in order after such an error: it is not a listener error, and the caller waits for the
        next connection as after \c EAGAIN (qore#9470).
    */
    DLLLOCAL static bool accept_connection_aborted(int err) {
        switch (err) {
#ifdef ECONNABORTED
            case ECONNABORTED:
#endif
#ifdef EPROTO
            case EPROTO:
#endif
#ifdef __linux__
            // Linux passes the network errors already pending on the new socket as errors of accept(), which are to be
            // handled like EAGAIN (accept(2)); EOPNOTSUPP is not one of them here, as it is also the error for a
            // listening socket that is not a stream socket
#ifdef ENETDOWN
            case ENETDOWN:
#endif
#ifdef ENOPROTOOPT
            case ENOPROTOOPT:
#endif
#ifdef EHOSTDOWN
            case EHOSTDOWN:
#endif
#ifdef ENONET
            case ENONET:
#endif
#ifdef EHOSTUNREACH
            case EHOSTUNREACH:
#endif
#ifdef ENETUNREACH
            case ENETUNREACH:
#endif
#endif
                return true;
            default:
                return false;
        }
    }

    DLLLOCAL int accept_intern(ExceptionSink* xsink, struct sockaddr *addr, socklen_t *size) {
        assert(xsink);

        IoUseHelper io_use(*this);
        OptionalNonBlockingHelper onbh(*this, true, xsink);
        if (*xsink) {
            return -1;
        }

        while (true) {
            int err;
#ifdef DEBUG
            // test hook: this accept() fails with the given error, without taking a connection from the queue; the
            // error is handled below as one that accept() returned
            if (int dbg_err = dbg_accept_errno.exchange(0)) {
                errno = dbg_err;
                err = dbg_err;
            } else
#endif
            {
                int rc = qore_accept_nonblock(io_use.getDescriptor(), addr, size);
                if (rc != QORE_INVALID_SOCKET) {
                    // the accepted socket is non-blocking, as every socket of the library is (see
                    // qore_socket_cloexec_nonblock()); the TLS handshake of an accepted socket is a non-blocking poll
                    // operation step, which handles SSL_ERROR_WANT_READ / SSL_ERROR_WANT_WRITE
                    return rc;
                }
                err = sock_get_error();
            }
            if (err == EINTR) {
                continue;
            }
            if (err == EAGAIN
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
                    || err == EWOULDBLOCK
#endif
                    ) {
                return QSE_TIMEOUT;
            }
            // the peer of a queued connection reset or aborted it before it was accepted: accept() took the
            // connection from the queue and failed, but the listening socket is in order (BSD and macOS report
            // ECONNABORTED, some systems EPROTO); the caller waits for the next connection as after EAGAIN, and as
            // the poll is level-triggered, a connection still queued is accepted at once (qore#9470)
            if (accept_connection_aborted(err)) {
                return QSE_TIMEOUT;
            }

#ifndef _Q_WINDOWS
            // the accept of a system without accept4() refuses a blocking listening socket (EINVAL; qore#8844): the
            // descriptor was made non-blocking above, so its mode was changed outside of this object (a process or
            // module that shares its open file description)
#if defined(__linux__) && defined(SOCK_CLOEXEC)
            bool accept_fallback = !qore_sock_cloexec_atomic();
#else
            bool accept_fallback = true;
#endif
            if (err == EINVAL && accept_fallback) {
                int fl = fcntl(io_use.getDescriptor(), F_GETFL);
                if (fl >= 0 && !(fl & O_NONBLOCK)) {
                    xsink->raiseException("SOCKET-ACCEPT-ERROR", "error in accept(): the listening socket must be "
                        "non-blocking, but its mode was changed to blocking outside of this object");
                    return -1;
                }
            }
#endif
            // a failed accept() wrote no peer address to addr: the error has none (qore#7565)
            qore_socket_error(xsink, "SOCKET-ACCEPT-ERROR", "error in accept()");
            return -1;
        }
    }

    // returns a new socket
    DLLLOCAL int accept_internal(ExceptionSink* xsink, SocketSource* source) {
        assert(xsink);
        if (sock == QORE_INVALID_SOCKET) {
            xsink->raiseException("SOCKET-NOT-OPEN", "socket must be opened, bound, and in a listening state before "
                "new connections can be accepted");
            return QSE_NOT_OPEN;
        }
        if (in_op >= 0) {
            if (in_op == q_gettid()) {
                se_in_op("Socket", "accept", xsink);
                return QSE_IN_OP;
            }
            se_in_op_thread("Socket", "accept", xsink);
            return QSE_IN_OP_THREAD;
        }
        int rc;
        if (sfamily == AF_UNIX) {
#ifdef _Q_WINDOWS
            xsink->raiseException("SOCKET-ACCEPT-ERROR", "UNIX sockets are not available under Windows");
            return -1;
#else
            struct sockaddr_un addr_un;

#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
            // on HPUX 64-bit the OS defines socklen_t to be 8 bytes
            // but the library expects a 32-bit value
            int size = sizeof(struct sockaddr_un);
#else
            socklen_t size = sizeof(struct sockaddr_un);
#endif
            rc = accept_intern(xsink, (struct sockaddr *)&addr_un, (socklen_t *)&size);
            //printd(1, "qore_socket_private::accept_internal() " QSD " bytes returned\n", size);

            if (rc >= 0 && source) {
                QoreStringNode* addr = new QoreStringNode(enc.load());
                addr->sprintf("UNIX socket: %s", socketname.c_str());
                source->priv->setAddress(addr);
                source->priv->setHostName("localhost");
            }
#endif // windows
        } else if (sfamily == AF_INET || sfamily == AF_INET6) {
            struct sockaddr_storage addr_in;
#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
            // on HPUX 64-bit the OS defines socklen_t to be 8 bytes
            // but the library expects a 32-bit value
            int size = sizeof(addr_in);
#else
            socklen_t size = sizeof(addr_in);
#endif

            rc = accept_intern(xsink, (struct sockaddr *)&addr_in, (socklen_t *)&size);
            //printd(1, "qore_socket_private::accept_internal() rc: %d, %d bytes returned\n", rc, size);

            if (rc >= 0 && source) {
                if (reportsIpv4MappedAsIpv4()) {
                    socklen_t addr_len = size;
                    unmapIpv4MappedAddr(addr_in, addr_len);
                }
                // get ipv4 or ipv6 address
                char ifname[INET6_ADDRSTRLEN];
                if (inet_ntop(addr_in.ss_family, qore_get_in_addr((struct sockaddr *)&addr_in), ifname,
                    sizeof(ifname))) {
                    source->priv->setHostName(ifname);
                    source->priv->setAddress(ifname);
                }
            }
        } else {
            // should not happen
            xsink->raiseException("SOCKET-ACCEPT-ERROR", "do not know how to accept connections with address "
                "family %d", sfamily);
            rc = -1;
        }
        return rc;
    }

    DLLLOCAL QoreHashNode* getEvent(int event, int source = QORE_SOURCE_SOCKET) const {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        if (event_arg) {
            h->setKeyValue("arg", event_arg.refSelf(), nullptr);
        }

        h->setKeyValue("event", event, nullptr);
        h->setKeyValue("source", source, nullptr);
        h->setKeyValue("id", (int64)this, nullptr);

        return h.release();
    }

    DLLLOCAL void cleanupQueues(ExceptionSink* xsink) {
        Queue* old_event_queue = nullptr;
        QoreValue old_event_arg;
        {
            AutoLocker al(event_queue_m);
            if (event_queue) {
                // the queue is released also when the event cannot be allocated (std::bad_alloc): this runs when the
                // object is destroyed, which cannot fail with an exception of C++, so the failure is raised in the
                // sink instead (qore#8772)
                try {
                    event_queue->pushAndTakeRef(getEvent(QORE_EVENT_DELETED));
                } catch (const std::bad_alloc&) {
                    qore_raise_allocation_failure(xsink, "the event of the deletion of a socket");
                }

                old_event_queue = event_queue;
                old_event_arg = event_arg;
                event_queue = nullptr;
                event_arg = QoreValue();
                event_data = false;
            }
        }
        if (old_event_arg) {
            old_event_arg.discard(xsink);
        }
        if (old_event_queue) {
            old_event_queue->deref(xsink);
        }
        clearWarningQueue(xsink);
    }

    DLLLOCAL void setEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
        Queue* old_queue = nullptr;
        QoreValue old_arg;
        {
            AutoLocker al(event_queue_m);
            old_queue = event_queue;
            old_arg = event_arg;
            event_queue = q;
            event_arg = arg;
            event_data = with_data;
        }
        if (old_arg) {
            old_arg.discard(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

    DLLLOCAL bool hasEventQueue() const {
        AutoLocker al(event_queue_m);
        return event_queue;
    }

    DLLLOCAL bool isEventDataEnabled() const {
        AutoLocker al(event_queue_m);
        return event_queue && event_data;
    }

    DLLLOCAL Queue* getEventQueue() const {
        AutoLocker al(event_queue_m);
        return event_queue;
    }

    DLLLOCAL void swapEventQueueState(qore_socket_private& s) {
        if (&s == this) {
            return;
        }

        qore_socket_private* first;
        qore_socket_private* second;
        if (std::less<qore_socket_private*>()(this, &s)) {
            first = this;
            second = &s;
        } else {
            first = &s;
            second = this;
        }

        AutoLocker al(first->event_queue_m);
        AutoLocker bl(second->event_queue_m);

        std::swap(event_queue, s.event_queue);
        std::swap(event_arg, s.event_arg);
        std::swap(event_data, s.event_data);
    }

    DLLLOCAL void do_start_ssl_event() {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            event_queue->pushAndTakeRef(getEvent(QORE_EVENT_START_SSL));
        }
    }

    DLLLOCAL void do_ssl_established_event() {
        // taken before event_queue_m, which close_internal() locks with close_m held
        SslRef s = getSsl();
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_SSL_ESTABLISHED), nullptr);
            // the connection is gone if another thread closed the socket
            if (s) {
                h->setKeyValue("cipher", new QoreStringNode(s->getCipherName()), nullptr);
                h->setKeyValue("cipher_version", new QoreStringNode(s->getCipherVersion()), nullptr);
            }
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_connect_event(int af, const struct sockaddr* addr, const char* target,
            const char* service = nullptr, int prt = -1) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_CONNECTING), nullptr);
            QoreStringNode* str = q_addr_to_string2(addr);
            if (str) {
                h->setKeyValue("address", str, nullptr);
            } else {
                h->setKeyValue("error", q_strerror(sock_get_error()), nullptr);
            }
            q_af_to_hash(af, **h, nullptr);
            h->setKeyValue("target", new QoreStringNode(target), nullptr);
            if (service)
                h->setKeyValue("service", new QoreStringNode(service), nullptr);
            if (prt != -1)
                h->setKeyValue("port", prt, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_connected_event() {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            event_queue->pushAndTakeRef(getEvent(QORE_EVENT_CONNECTED));
        }
    }

    DLLLOCAL void do_data_event_intern(int event, int source, const QoreStringNode& str) const {
        AutoLocker al(event_queue_m);
        if (event_queue && event_data && str.size()) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            h->setKeyValue("data", str.refSelf(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_data_event(int event, int source, const QoreStringNode& str) const {
        do_data_event_intern(event, source, str);
    }

    DLLLOCAL void do_data_event(int event, int source, const BinaryNode& b) const {
        AutoLocker al(event_queue_m);
        if (event_queue && event_data && b.size()) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            h->setKeyValue("data", b.refSelf(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_data_event(int event, int source, const void* data, size_t size) const {
        AutoLocker al(event_queue_m);
        if (event_queue && event_data && size) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            SimpleRefHolder<BinaryNode> b(new BinaryNode);
            b->append(data, size);
            h->setKeyValue("data", b.release(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_header_event(int event, int source, const QoreHashNode& hdr) const {
        AutoLocker al(event_queue_m);
        if (event_queue && event_data && !hdr.empty()) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            h->setKeyValue("headers", hdr.refSelf(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_chunked_read(int event, size_t bytes, size_t total_read, int source) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            if (event == QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED)
                h->setKeyValue("read", bytes, nullptr);
            else
                h->setKeyValue("size", bytes, nullptr);
            h->setKeyValue("total_read", total_read, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_read_http_header(int event, const QoreHashNode* headers, int source) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(event, source), nullptr);
            h->setKeyValue("headers", headers->hashRefSelf(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_send_http_message_event(const QoreString& str, const QoreHashNode* headers, int source) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_HTTP_SEND_MESSAGE, source), nullptr);
            h->setKeyValue("message", new QoreStringNode(str), nullptr);
            //printd(5, "do_send_http_message_event() str='%s' headers: %p (%d %s)\n", str.c_str(), headers, headers->getType(), headers->getTypeName());
            h->setKeyValue("headers", headers->copy(), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_close_event() {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            event_queue->pushAndTakeRef(getEvent(QORE_EVENT_CHANNEL_CLOSED));
        }
    }

    DLLLOCAL void do_read_event(size_t bytes_read, size_t total_read, size_t bufsize = 0, int source = QORE_SOURCE_SOCKET) {
        // post bytes read on event queue, if any
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_PACKET_READ, source), nullptr);
            h->setKeyValue("read", bytes_read, nullptr);
            h->setKeyValue("total_read", total_read, nullptr);
            // set total bytes to read and remaining bytes if bufsize > 0
            if (bufsize > 0)
                h->setKeyValue("total_to_read", bufsize, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_send_event(int bytes_sent, int total_sent, int bufsize) {
        // post bytes sent on event queue, if any
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_PACKET_SENT), nullptr);
            h->setKeyValue("sent", bytes_sent, nullptr);
            h->setKeyValue("total_sent", total_sent, nullptr);
            h->setKeyValue("total_to_send", bufsize, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_resolve_event(const char* host, const char* service = 0) {
        // post bytes sent on event queue, if any
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_HOSTNAME_LOOKUP), nullptr);
            if (host)
                h->setKeyValue("name", new QoreStringNode(host), nullptr);
            if (service)
                h->setKeyValue("service", new QoreStringNode(service), nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_resolved_event(const struct sockaddr* addr) {
        // post bytes sent on event queue, if any
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_HOSTNAME_RESOLVED), nullptr);
            QoreStringNode* str = q_addr_to_string2(addr);
            if (str)
                h->setKeyValue("address", str, nullptr);
            else
                h->setKeyValue("error", q_strerror(sock_get_error()), nullptr);
            int prt = q_get_port_from_addr(addr);
            if (prt > 0)
                h->setKeyValue("port", prt, nullptr);
            q_af_to_hash(addr->sa_family, **h, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_content_length_event(size_t len, int source) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_HTTP_CONTENT_LENGTH, source), nullptr);
            h->setKeyValue("len", len, nullptr);
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL void do_redirect_event(const QoreStringNode* loc, const QoreStringNode* msg, int source) {
        AutoLocker al(event_queue_m);
        if (event_queue) {
            ReferenceHolder<QoreHashNode> h(getEvent(QORE_EVENT_HTTP_REDIRECT, source), nullptr);
            if (loc) {
                h->setKeyValue("location", loc->refSelf(), nullptr);
            }
            if (msg) {
                h->setKeyValue("status_message", msg->refSelf(), nullptr);
            }
            event_queue->pushAndTakeRef(h.release());
        }
    }

    DLLLOCAL int64 getObjectIDForEvents() const {
        return (int64)this;
    }

    DLLLOCAL bool peekSslApplicationData(const char* mname, ExceptionSink* xsink) {
        assert(xsink);

        IoUseHelper io_use(*this);
        SSLSocketHelper* s = io_use.getSsl();
        if (!s) {
            se_not_open("Socket", mname, xsink);
            return false;
        }

        OptionalNonBlockingHelper nbh(*this, true, xsink);
        if (*xsink) {
            return false;
        }

        size_t real_io = 0;
        int rc = s->doNonBlockingIo(xsink, mname, rbuf, 1, PEEK, real_io);
        if (*xsink) {
            return false;
        }
        return !rc && real_io > 0;
    }

    DLLLOCAL int close_and_exit() {
        if (sock != QORE_INVALID_SOCKET)
            close_and_reset();
        return -1;
    }

    DLLLOCAL bool getKeepOpenOnPeerEof() const {
        return keep_open_on_eof.load(std::memory_order_acquire);
    }

    DLLLOCAL void setKeepOpenOnPeerEof(bool enabled) {
        keep_open_on_eof.store(enabled, std::memory_order_release);
        peer_eof_kept_open.store(false, std::memory_order_release);
    }

    DLLLOCAL void markPeerEofKeptOpen() {
        peer_eof_kept_open.store(true, std::memory_order_release);
    }

    DLLLOCAL bool wasPeerEofKeptOpen() const {
        return peer_eof_kept_open.load(std::memory_order_acquire);
    }

    DLLLOCAL void resetCloseInterrupt() {
        pre_close_interrupt_fired.store(false, std::memory_order_release);
        keep_open_on_eof.store(false, std::memory_order_release);
        peer_eof_kept_open.store(false, std::memory_order_release);
#ifdef DEBUG
        // a reset requested for the previous connection does not apply to the new one
        dbg_abortive_close.store(false, std::memory_order_release);
#endif
    }

    //! Sets the destination that the next connection, which is made to a proxy, is made for
    /** A proxy connects to the destination on the client's behalf, so a sandbox has to allow the destination as
        well as the proxy: the next INET connection checks every address of @a host against the sandbox that governs
        it before it connects to the proxy.  The value is consumed by that connection.
    */
    DLLLOCAL void setSandboxProxyTarget(const char* host, int port) {
        sandbox_proxy_target_host = host ? host : "";
        sandbox_proxy_target_service = std::to_string(port);
    }

    //! Records where the current connection leads; cleared when the socket is closed
    /** Set by the asynchronous connect operations when the connection is made, so a connection pool can check the
        destinations against the network sandbox of later callers before it hands the connection to them.
    */
    DLLLOCAL void setConnectedDestinations(std::shared_ptr<const QoreConnectionDestinations> d) {
        std::lock_guard<std::mutex> l(connected_destinations_lock);
        connected_destinations.swap(d);
    }

    //! Returns where the current connection leads, or a null pointer if no asynchronous connect recorded it
    DLLLOCAL std::shared_ptr<const QoreConnectionDestinations> getConnectedDestinations() const {
        std::lock_guard<std::mutex> l(connected_destinations_lock);
        return connected_destinations;
    }

    //! Takes the destination set with setSandboxProxyTarget(), if any
    DLLLOCAL void takeSandboxProxyTarget(std::string& host, std::string& service) {
        host.clear();
        service.clear();
        host.swap(sandbox_proxy_target_host);
        service.swap(sandbox_proxy_target_service);
    }

    //! Returns the descriptor generation from which a connection that is started owns the socket (qore#7003)
    /** Called after the connection closed the socket: the generation is read with @ref close_m held while the socket
        has no descriptor, and a descriptor that another thread gave the socket since is closed first (with the full
        close); a close by another thread after this ends the connection, and one before it precedes the connection.

        A socket does no locking of its own besides its close (see QoreSocket): its user serializes its operations.
        A Socket object refuses the operation of another thread while a connection has the socket
        (SOCKET-ASYNC-MODE-ERROR), and a connection made after another one closes the socket first, so the later
        connection wins.  A descriptor that is closed here can therefore only come from a C++ caller that breaks the
        rule; it is closed rather than left open or leaked.
    */
    DLLLOCAL uint32_t startConnectGeneration() {
        while (true) {
            {
                CloseLockHelper cl(*this);
                if (sock == QORE_INVALID_SOCKET) {
                    return fd_generation;
                }
            }
            // the full close, which also releases the TLS connection (with its recorded ALPN result) and the HTTP/2
            // session of the descriptor
            close_internal();
        }
    }

    //! Sets the state of a UNIX socket connection, if the socket was not closed since it had the given descriptor
    //! generation; returns false if it was (qore#7156)
    /** The state (the socket's path and family), where the connection leads, and the connected event are set and sent
        with @ref close_m held, where a close reads and clears them: a close after it comes after the connection, and
        its events after the connected event
    */
    DLLLOCAL bool setUnixConnectedIfGeneration(uint32_t gen, const char* path,
            std::shared_ptr<const QoreConnectionDestinations> dests) {
        CloseLockHelper cl(*this);
        if (sock == QORE_INVALID_SOCKET || fd_generation != gen) {
            return false;
        }
        socketname = path;
        sfamily = AF_UNIX;
        listening = false;
        resetCloseInterrupt();
        // the destinations' lock nests in close_m, as in the close
        setConnectedDestinations(std::move(dests));
        // the connected event is sent with close_m held, as the close sends its closed event, which orders them (no
        // connected event after a closed one); it takes only the event queue's locks (event_queue_m, then the
        // Queue's own lock), calls no user code and does not block: pushAndTakeRef() ignores a size limit and only
        // signals waiters, and an event refused by a deleted queue is released while the socket still references
        // its argument, so no destructor runs
        do_connected_event();
        return true;
    }

    //! Closes the socket's descriptor only if the socket has the given descriptor generation (qore#7156)
    /** A connection that failed closes the descriptor that it gave the socket, but not one that another caller gave
        the socket after a close
    */
    DLLLOCAL void closeIfGeneration(uint32_t gen) {
        {
            CloseLockHelper cl(*this);
            if (sock == QORE_INVALID_SOCKET || fd_generation != gen) {
                return;
            }
            close_and_reset_locked();
        }
        runPendingCloseWakes();
    }

    //! Sets the state of the connection that the socket's descriptor has, if the socket was not closed since it had
    //! the given descriptor generation; returns false if it was (qore#7003)
    /** Set with @ref close_m held, where a close resets it
    */
    /** The state, the host name (for SNI, issue #3053), where the connection leads, and the connected event are set
        and sent in the section with @ref close_m held where the generation is checked, where a close resets them:
        a close after it comes after the connection, and its events after the connected event

        @param host the host name of the connection, or nullptr
        @param dests where the connection leads

        @return true if the socket has the connection, false if it was closed (nothing is set then)
    */
    DLLLOCAL bool setConnectedIfGeneration(uint32_t gen, int family, int type, int protocol, int new_port,
            const char* host, std::shared_ptr<const QoreConnectionDestinations> dests) {
        CloseLockHelper cl(*this);
        if (sock == QORE_INVALID_SOCKET || fd_generation != gen) {
            return false;
        }
        sfamily = family;
        stype = type;
        sprot = protocol;
        port = new_port;
        listening = false;
        if (host) {
            client_target = host;
        }
        resetCloseInterrupt();
        // the destinations' lock nests in close_m, as in the close
        setConnectedDestinations(std::move(dests));
        // the connected event is sent with close_m held, as the close sends its closed event, which orders them (no
        // connected event after a closed one); it takes only the event queue's locks (event_queue_m, then the
        // Queue's own lock), calls no user code and does not block: pushAndTakeRef() ignores a size limit and only
        // signals waiters, and an event refused by a deleted queue is released while the socket still references
        // its argument, so no destructor runs
        do_connected_event();
        return true;
    }

    //! Sets the configured TCP user timeout of a TCP connection that the socket has (re-applied on each connection)
    /** @param family the connection's address family, as given to setConnectedIfGeneration()
        @param type the connection's socket type, as given to setConnectedIfGeneration()
    */
    DLLLOCAL void applyTcpUserTimeout(int family, int type) {
#ifdef TCP_USER_TIMEOUT
        if (tcp_user_timeout_ms > 0 && (family == AF_INET || family == AF_INET6) && type == SOCK_STREAM) {
            // the descriptor is used through a hold: a close by another thread meanwhile cannot give its number to
            // another socket while the option is set (qore#7003)
            IoUseHelper io_use(*this);
            int fd = io_use.getDescriptor();
            if (fd != QORE_INVALID_SOCKET) {
                unsigned int v = (unsigned int)tcp_user_timeout_ms;
                (void)setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, (SETSOCKOPT_ARG_4)&v, sizeof(v));
            }
        }
#endif
    }

    DLLLOCAL int sock_errno_err(const char* err, const char* desc, ExceptionSink* xsink) {
        //sock = QORE_INVALID_SOCKET;
        qore_socket_error(xsink, err, desc);
        return -1;
    }

    DLLLOCAL int set_non_blocking(bool non_blocking, ExceptionSink* xsink) {
        assert(xsink);
        // ignore call when socket already closed (e.g. during shutdown cleanup)
        if (sock == QORE_INVALID_SOCKET) {
            return -1;
        }
        // a socket of the library is non-blocking from its creation; only a descriptor that came from elsewhere
        // needs the system calls, once
        if (non_blocking && fd_nonblocking.load(std::memory_order_relaxed)) {
            return 0;
        }

#ifdef _Q_WINDOWS
        u_long mode = non_blocking ? 1 : 0;
        int rc = ioctlsocket(sock, FIONBIO, &mode);
        if (check_windows_rc(rc)) {
            return sock_errno_err("SOCKET-CONNECT-ERROR", "error in ioctlsocket(FIONBIO)", xsink);
        }
#else
        int arg;

        // get socket descriptor status flags
        if ((arg = fcntl(sock, F_GETFL, 0)) < 0) {
            return sock_errno_err("SOCKET-CONNECT-ERROR", "error in fcntl() getting socket descriptor status "
                "flag", xsink);
        }

        int new_arg = non_blocking
            ? (arg | O_NONBLOCK)    // set non-blocking
            : (arg & ~O_NONBLOCK);  // set blocking
        if (new_arg != arg && fcntl(sock, F_SETFL, new_arg) < 0) {
            return sock_errno_err("SOCKET-CONNECT-ERROR", "error in fcntl() setting socket descriptor status "
                "flag", xsink);
        }
#endif
        fd_nonblocking.store(non_blocking, std::memory_order_relaxed);
        //printd(5, "qore_socket_private::set_non_blocking() set: %d\n", non_blocking);

        return 0;
    }

    //! Sort addresses into interleaved IPv6/IPv4 order per RFC 8305
    DLLLOCAL static void sortAddressesHappyEyeballs(struct addrinfo* aip, std::vector<struct addrinfo*>& sorted,
            bool& multi_family) {
        std::vector<struct addrinfo*> v6, v4, other;
        for (struct addrinfo* p = aip; p; p = p->ai_next) {
            if (p->ai_family == AF_INET6) {
                v6.push_back(p);
            } else if (p->ai_family == AF_INET) {
                v4.push_back(p);
            } else {
                other.push_back(p);
            }
        }

        multi_family = !v6.empty() && !v4.empty();

        // Interleave: v6 first, then v4, then any others
        size_t i6 = 0, i4 = 0;
        while (i6 < v6.size() || i4 < v4.size()) {
            if (i6 < v6.size()) {
                sorted.push_back(v6[i6++]);
            }
            if (i4 < v4.size()) {
                sorted.push_back(v4[i4++]);
            }
        }
        for (auto* p : other) {
            sorted.push_back(p);
        }
    }

    // returns 0 = success, -1 = error
    DLLLOCAL int openUNIX(int sock_type = SOCK_STREAM, int protocol = 0) {
        if (sock != QORE_INVALID_SOCKET)
            close();

        assert(sock == QORE_INVALID_SOCKET);
        if ((sock = qore_socket_cloexec_nonblock(AF_UNIX, sock_type, protocol)) == QORE_INVALID_SOCKET) {
            return -1;
        }
        sock_fork_generation = qore_fork_get_generation();
        fd_nonblocking.store(true, std::memory_order_relaxed);
        resetCloseInterrupt();

        sfamily = AF_UNIX;
        stype = sock_type;
        sprot = protocol;
        port = -1;
        listening = false;
        return 0;
    }

    // returns 0 = success, -1 = error
    DLLLOCAL int openINET(int family = AF_INET, int sock_type = SOCK_STREAM, int protocol = 0) {
        if (sock != QORE_INVALID_SOCKET)
            close();

        assert(sock == QORE_INVALID_SOCKET);
        if ((sock = qore_socket_cloexec_nonblock(family, sock_type, protocol)) == QORE_INVALID_SOCKET) {
            return -1;
        }
        sock_fork_generation = qore_fork_get_generation();
        fd_nonblocking.store(true, std::memory_order_relaxed);
        resetCloseInterrupt();

        sfamily = family;
        stype = sock_type;
        sprot = protocol;
        port = -1;
        listening = false;
        return 0;
    }

    DLLLOCAL int reuse(int opt) {
        //printf("qore_socket_private::reuse(%s)\n", opt ? "true" : "false");
        return setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
    }

    //! Makes the open IPv6 socket accept IPv4 traffic as well, as IPv4-mapped IPv6 addresses (RFC 3493 section 5.3)
    /** The option is always set explicitly, because the default differs between systems (Linux follows the
        \c net.ipv6.bindv6only sysctl and macOS the \c net.inet6.ip6.v6only sysctl, which are 0 by default; Windows
        and FreeBSD default to IPv6-only sockets).

        @return 0 for success, -1 if the system does not support dual-stack sockets
    */
    DLLLOCAL int setDualStack() {
        assert(sock != QORE_INVALID_SOCKET);
        assert(sfamily == AF_INET6);
#ifdef IPV6_V6ONLY
        int opt = 0;
        return setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, (SETSOCKOPT_ARG_4)&opt, sizeof(int));
#else
        sock_set_raw_error(ENOPROTOOPT);
        return -1;
#endif
    }

    // the only place where xsink is optional; the caller checks the bind against the sandbox, with the manager it
    // resolved on the thread that requested the bind, which it also passes for the bind's own checks of the port; see
    // qore_socket_bind_unshadowed().  A caller that gives no xsink can give cancel_xsink, which only receives the
    // exception of a cancellation of the bind (the error number is then ECANCELED)
    DLLLOCAL int bindIntern(struct sockaddr* ai_addr, size_t ai_addrlen, int prt, bool reuseaddr,
            QoreSandboxManager* sandbox_manager, ExceptionSink* xsink = nullptr,
            ExceptionSink* cancel_xsink = nullptr) {
        reuse(reuseaddr);

        if (qore_socket_bind_unshadowed(sock, ai_addr, ai_addrlen, stype, sandbox_manager,
                xsink ? xsink : cancel_xsink) == QORE_SOCKET_ERROR) {
            // capture the bind() errno before close(), which invokes ::shutdown()
            // on the not-yet-connected socket and clobbers errno with ENOTCONN —
            // hiding the real reason (EADDRINUSE, EACCES, EAFNOSUPPORT, ...) from
            // callers that read errno via sock_get_raw_error() after we return
            // (e.g. qore_socket_bind_inet_resolved_direct's multi-address loop).
            int bind_errno = sock_get_raw_error();
            // a cancelled bind has raised its exception
            if (xsink && !(bind_errno == ECANCELED && *xsink))
                qore_socket_error(xsink, "SOCKET-BIND-ERROR", "error in bind()", 0, 0, 0, ai_addr);
            close();
            sock_set_raw_error(bind_errno);
            return -1;
        }

        // set port number
        if (prt)
            port = prt;
        else {
            // get port number
#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
            // on HPUX 64-bit the OS defines socklen_t to be 8 bytes, but the library expects a 32-bit value
            int len = ai_addrlen;
#else
            socklen_t len = ai_addrlen;
#endif

            if (getsockname(sock, ai_addr, &len))
                port = -1;
            else
                port = q_get_port_from_addr(ai_addr);
        }
        return 0;
    }

    // bind to UNIX domain socket file
    //! binds to a UNIX socket path
    /** @param pinned_addr the address of the path pinned under a sandbox policy (qore#7518), if any
        @param upin the pin of the path, if any; the directory held is taken to remove the socket file on close
    */
    DLLLOCAL int bindUNIX(ExceptionSink* xsink, const char* name, int socktype = SOCK_STREAM, int protocol = 0,
            const struct sockaddr_un* pinned_addr = nullptr, QoreUnixSocketPin* upin = nullptr) {
        assert(xsink);
#ifdef _Q_WINDOWS
        xsink->raiseException("SOCKET-BINDUNIX-ERROR", "UNIX sockets are not available under Windows");
        return -1;
#else
        close();

        // a path that does not fit the socket address is refused before it is copied (issue #6910)
        if (qore_socket_check_unix_path(name, "SOCKET-BIND-ERROR", xsink)) {
            return -1;
        }

        // try to open socket if necessary
        if (openUNIX(socktype, protocol)) {
            xsink->raiseErrnoException("SOCKET-BIND-ERROR", errno, "error opening UNIX socket ('%s') for bind",
                qore_msg_path(name).c_str());
            return -1;
        }

        struct sockaddr_un addr;
        addr.sun_family = AF_UNIX;
        // copy path and terminate if necessary
        strncpy(addr.sun_path, name, sizeof(addr.sun_path) - 1);
        addr.sun_path[sizeof(addr.sun_path) - 1] = '\0';

#if defined(__FreeBSD__)
        if (upin && upin->at) {
            // the socket file is created relative to the directory pinned
            struct sockaddr_un baddr = *pinned_addr;
            if (::bindat(upin->fd, sock, reinterpret_cast<struct sockaddr*>(&baddr), sizeof(struct sockaddr_un))) {
                int bind_errno = errno;
                qore_socket_error(xsink, "SOCKET-BIND-ERROR", "error in bind()", 0, 0, 0,
                    reinterpret_cast<struct sockaddr*>(&addr));
                close();
                sock_set_raw_error(bind_errno);
                return -1;
            }
        } else
#endif
        {
#ifdef __APPLE__
            // a name relative to the directory held is bound with the thread's working directory set to it
            std::unique_ptr<QoreThreadCwdHelper> cwd;
            if (upin && upin->thread_cwd) {
                cwd.reset(new QoreThreadCwdHelper(upin->fchdir_np, upin->fd));
                if (!*cwd) {
                    xsink->raiseErrnoException("SOCKET-BIND-ERROR", errno, "cannot bind UNIX socket '%s'",
                        qore_msg_path(name).c_str());
                    close();
                    return -1;
                }
            }
#endif
            struct sockaddr_un baddr = pinned_addr ? *pinned_addr : addr;
            // the error of a pinned bind names the path as given, not the address of the path pinned
            if (bindIntern(reinterpret_cast<struct sockaddr*>(&baddr), sizeof(struct sockaddr_un), -1, false, nullptr,
                    pinned_addr ? nullptr : xsink, pinned_addr ? xsink : nullptr)) {
                if (pinned_addr && !*xsink) {
                    int bind_errno = sock_get_raw_error();
                    qore_socket_error(xsink, "SOCKET-BIND-ERROR", "error in bind()", 0, 0, 0,
                        reinterpret_cast<struct sockaddr*>(&addr));
                    sock_set_raw_error(bind_errno);
                }
                return -1;
            }
        }

        // save socket file name for deleting on close
        socketname = addr.sun_path;
        // delete UNIX domain socket on close
        del = true;
        // a socket file created in a pinned directory is removed from that directory (qore#7518)
        if (upin) {
            assert(socket_dirfd < 0);
            socket_dirfd = upin->fd;
            upin->fd = -1;
            socket_leaf = upin->leaf;
        }
        return 0;
#endif // windows
    }

    //! Converts an IPv4-mapped IPv6 socket address (<tt>::ffff:a.b.c.d</tt>) to the IPv4 socket address it represents
    /** A dual-stack IPv6 socket carries the traffic of IPv4 nodes with IPv4-mapped IPv6 addresses (RFC 4291 section
        2.5.5.2); the node is an IPv4 node, so it is reported with its IPv4 address and address family.  Other
        addresses are left unchanged.
    */
    DLLLOCAL static void unmapIpv4MappedAddr(struct sockaddr_storage& addr, socklen_t& len) {
        if (addr.ss_family != AF_INET6) {
            return;
        }
        const struct sockaddr_in6* in6 = reinterpret_cast<const struct sockaddr_in6*>(&addr);
        if (!IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr)) {
            return;
        }
        struct sockaddr_in in4 = {};
        in4.sin_family = AF_INET;
        in4.sin_port = in6->sin6_port;
        memcpy(&in4.sin_addr, &in6->sin6_addr.s6_addr[12], sizeof(in4.sin_addr));
        addr = {};
        memcpy(&addr, &in4, sizeof(in4));
        len = sizeof(in4);
    }

    //! Returns true if addresses of this socket are reported as IPv4 addresses when they are IPv4-mapped
    /** A stream socket hides the address family of its peer once it is connected, so an IPv4 peer is reported as
        an IPv4 peer even if a dual-stack IPv6 socket carries its traffic.  A datagram socket is left as it is,
        because the application addresses each datagram with the address family of the socket.
    */
    DLLLOCAL bool reportsIpv4MappedAsIpv4() const {
        return stype == SOCK_STREAM && sfamily == AF_INET6;
    }

    DLLLOCAL int getPeerSockAddr(ExceptionSink* xsink, struct sockaddr_storage& addr, socklen_t& len) const {
        assert(xsink);
        if (sock == QORE_INVALID_SOCKET) {
            se_not_open("Socket", "getPeerInfo", xsink);
            return -1;
        }

        len = sizeof addr;
        if (getpeername(sock, (struct sockaddr*)&addr, &len)) {
            qore_socket_error(xsink, "SOCKET-GETPEERINFO-ERROR", "error in getpeername()");
            return -1;
        }
        if (reportsIpv4MappedAsIpv4()) {
            unmapIpv4MappedAddr(addr, len);
        }

        return 0;
    }

    //! Returns the effective \c IPV6_V6ONLY option of the socket: 1 if set, 0 if not, -1 if it cannot be read
    DLLLOCAL int getV6Only() const {
        int v6only = 0;
        socklen_t vlen = sizeof(v6only);
        if (getsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, (GETSOCKOPT_ARG_4)&v6only, &vlen)) {
            return -1;
        }
        return v6only ? 1 : 0;
    }

    //! Gets the local address of the socket
    /** @param v6only if not null, set to the effective \c IPV6_V6ONLY option (0 or 1) when the address reported is
        an IPv6 address, otherwise to -1
    */
    DLLLOCAL int getSocketSockAddr(ExceptionSink* xsink, struct sockaddr_storage& addr, socklen_t& len,
            int* v6only = nullptr) const {
        assert(xsink);
        if (v6only) {
            *v6only = -1;
        }
        if (sock == QORE_INVALID_SOCKET) {
            se_not_open("Socket", "getSocketInfo", xsink);
            return -1;
        }

#if defined(HPUX) && defined(__ia64) && defined(__LP64__)
        // on HPUX 64-bit the OS defines socklen_t to be 8 bytes, but the library expects a 32-bit value
        int local_len = sizeof addr;
#else
        socklen_t local_len = sizeof addr;
#endif

        if (getsockname(sock, (struct sockaddr*)&addr, &local_len)) {
            qore_socket_error(xsink, "SOCKET-GETSOCKETINFO-ERROR", "error in getsockname()");
            return -1;
        }

        len = local_len;
        if (reportsIpv4MappedAsIpv4()) {
            unmapIpv4MappedAddr(addr, len);
        }
        if (v6only && addr.ss_family == AF_INET6) {
            *v6only = getV6Only();
        }
        return 0;
    }

    // only called from qore-bound code - always with xsink
    DLLLOCAL QoreHashNode* getPeerInfo(ExceptionSink* xsink, bool host_lookup = true) const {
        struct sockaddr_storage addr;
        socklen_t len;
        if (getPeerSockAddr(xsink, addr, len)) {
            return 0;
        }
        return getAddrInfo(addr, len, host_lookup);
    }

    // only called from qore-bound code - always with xsink
    DLLLOCAL QoreHashNode* getSocketInfo(ExceptionSink* xsink, bool host_lookup = true) const {
        struct sockaddr_storage addr;
        socklen_t len;
        int v6only;
        if (getSocketSockAddr(xsink, addr, len, &v6only)) {
            return 0;
        }
        return getAddrInfo(addr, len, host_lookup, socketname, v6only);
    }

    DLLLOCAL QoreHashNode* getAddrInfo(const struct sockaddr_storage& addr, socklen_t len,
            bool host_lookup = true) const {
        return getAddrInfo(addr, len, host_lookup, socketname);
    }

    DLLLOCAL static QoreHashNode* getAddrInfo(const struct sockaddr_storage& addr, socklen_t len, bool host_lookup,
            const std::string& socketname, int v6only = -1) {
        const char* hostname = nullptr;
        char host[INET6_ADDRSTRLEN];
        if ((addr.ss_family == AF_INET || addr.ss_family == AF_INET6) && host_lookup
                && inet_ntop(addr.ss_family, qore_get_in_addr((struct sockaddr*)&addr), host, sizeof(host))) {
            hostname = host;
        }
        return makeAddrInfo(addr, len, socketname, hostname, v6only);
    }

    //! Makes a socket information hash
    /** @param v6only the effective \c IPV6_V6ONLY option of an IPv6 socket (0 or 1), reported as the \c v6only key;
        -1 to leave the key out (non-IPv6 addresses and peer addresses)
    */
    DLLLOCAL static QoreHashNode* makeAddrInfo(const struct sockaddr_storage& addr, socklen_t len,
            const std::string& socketname, const char* hostname = nullptr, int v6only = -1) {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

        if (addr.ss_family == AF_INET || addr.ss_family == AF_INET6) {
            if (hostname && *hostname) {
                QoreStringNode* hoststr = new QoreStringNode(hostname);
                h->setKeyValue("hostname", hoststr, 0);
                h->setKeyValue("hostname_desc", QoreAddrInfo::getAddressDesc(addr.ss_family, hoststr->c_str()), 0);
            }

            // get ipv4 or ipv6 address
            char ifname[INET6_ADDRSTRLEN];
            if (inet_ntop(addr.ss_family, qore_get_in_addr((struct sockaddr*)&addr), ifname, sizeof(ifname))) {
                QoreStringNode* addrstr = new QoreStringNode(ifname);
                h->setKeyValue("address", addrstr, 0);
                h->setKeyValue("address_desc", QoreAddrInfo::getAddressDesc(addr.ss_family, addrstr->c_str()), 0);
            }

            int tport;
            if (addr.ss_family == AF_INET) {
                struct sockaddr_in* s = (struct sockaddr_in*)&addr;
                tport = ntohs(s->sin_port);
            } else {
                struct sockaddr_in6* s = (struct sockaddr_in6*)&addr;
                tport = ntohs(s->sin6_port);
            }

            h->setKeyValue("port", tport, 0);
            if (addr.ss_family == AF_INET6 && v6only >= 0) {
                h->setKeyValue("v6only", static_cast<bool>(v6only), 0);
            }
        }
#ifndef _Q_WINDOWS
        else if (addr.ss_family == AF_UNIX) {
            QoreStringNode* addrstr;
            if (!socketname.empty()) {
                addrstr = new QoreStringNode(socketname);
            } else {
                // for accepted connections, get the address from the sockaddr_un structure
                struct sockaddr_un* sun = (struct sockaddr_un*)&addr;
                if (len > offsetof(struct sockaddr_un, sun_path) && sun->sun_path[0]) {
                    addrstr = new QoreStringNode(sun->sun_path);
                } else {
                    addrstr = new QoreStringNode("<anonymous unix socket>");
                }
            }
            h->setKeyValue("address", addrstr, 0);
            h->setKeyValue("address_desc", QoreAddrInfo::getAddressDesc(addr.ss_family, addrstr->c_str()), 0);
        }
#endif

        h->setKeyValue("family", addr.ss_family, 0);
        h->setKeyValue("familystr", new QoreStringNode(QoreAddrInfo::getFamilyName(addr.ss_family)), 0);

        return h.release();
    }

    // set backwards-compatible object members on accept
    // to be (hopefully) deleted in a future version of qore
    DLLLOCAL static void setAccept(QoreObject* o, const QoreHashNode& info) {
        QoreValue family = info.getKeyValue("family");
        QoreValue address = info.getKeyValue("address");
        if (address.getType() != NT_STRING) {
            return;
        }

        int64 family_id = family.getType() == NT_INT ? family.getAsBigInt() : -1;
        if (family_id == AF_INET || family_id == AF_INET6) {
            o->setValue("source", address.refSelf(), 0);

            QoreValue hostname = info.getKeyValue("hostname");
            if (hostname.getType() == NT_STRING) {
                o->setValue("source_host", hostname.refSelf(), 0);
            }
        }
#ifndef _Q_WINDOWS
        else if (family_id == AF_UNIX) {
            QoreStringNode* astr = new QoreStringNode;
            // note: the address can be held in inline short string storage, which has no
            // QoreStringNode, so the data helper must be used to read the bytes
            QoreStringDataHelper addr_data(address);
            astr->sprintf("UNIX socket: %s", addr_data ? addr_data.c_str() : "");
            o->setValue("source", astr, 0);
            o->setValue("source_host", new QoreStringNode("localhost"), 0);
        }
#endif
    }

    //! Takes the exception of a failed read that has data to return and keeps it for the next read (qore#9962)
    DLLLOCAL void deferRecvError(ExceptionSink* xsink);

    //! Raises the exception kept by deferRecvError(), if any; a TLS connection is closed then, as after any failed read
    /** Must be called by each read of the connection, and each check for data to read, when no buffered data is left

        @return true if an exception was raised
    */
    DLLLOCAL bool raiseDeferredRecvError(ExceptionSink* xsink) {
        return deferred_recv_error && raiseDeferredRecvErrorIntern(xsink);
    }

    DLLLOCAL bool raiseDeferredRecvErrorIntern(ExceptionSink* xsink);

    //! read one byte from buffer
    /**
        @param output output char

        @return -1 = no data in buffer, 0 = OK
    */
    DLLLOCAL int readByteFromBuffer(char& output) {
        // must be checked if open/connected before this function is called
        assert(sock != QORE_INVALID_SOCKET);

        // always returned buffered data first
        if (!buflen) {
            return -1;
        }

        output = *(rbuf + bufoffset);
        if (buflen == 1) {
            buflen = 0;
            bufoffset = 0;
        } else {
            --buflen;
            ++bufoffset;
        }
        return 0;
    }

    //! raises the exception for HTTP data over the limit (qore#6867)
    /** @param xsink for the exception
        @param max_size the limit in bytes
        @param what what is read: \c "header", \c "chunked body trailer" or \c "chunk size line"
    */
    DLLLOCAL static void raiseHttpHeaderTooLarge(ExceptionSink* xsink, size_t max_size, const char* what) {
        xsink->raiseException("HTTP-HEADER-TOO-LARGE", "the HTTP %s received exceeds the maximum size of %zu bytes; "
            "the limit can be changed with Socket::setMaxHeaderSize()", what, max_size);
    }

    //! limits the size of what a receive until a pattern state reads, for the reader of an HTTP header or trailer
    //! section or of a chunk size line (qore#6867)
    /** @param xsink for the exception
        @param state the state, which must be a SocketRecvUntilBytesPollState
        @param max_size the limit of the whole section in bytes
        @param used the size of the part of the section that was read before this state, which is counted in the
            limit
        @param what what is read: \c "header", \c "chunked body trailer" or \c "chunk size line"; a header is read
            up to the first empty line, whatever its line ends (see SocketRecvUntilBytesPollState::setHttpHeaderEnd())

        @return 0 if the state was limited, -1 if the part of the section read already leaves no room for the data of
        the state, and an exception was raised
    */
    DLLLOCAL static int limitHttpRead(ExceptionSink* xsink, AbstractPollState* state, size_t max_size, size_t used,
            const char* what) {
        assert(state);
        assert(dynamic_cast<SocketRecvUntilBytesPollState*>(state));
        // every reader of a header section ends it where its parser ends it: at the first empty line, whatever the
        // line ends (qore#7491)
        if (!strcmp(what, "header")) {
            static_cast<SocketRecvUntilBytesPollState*>(state)->setHttpHeaderEnd();
        }
        // a state limit of 0 means no limit: nothing is left, and the data to come cannot be empty
        if (used >= max_size) {
            raiseHttpHeaderTooLarge(xsink, max_size, what);
            return -1;
        }
        static_cast<SocketRecvUntilBytesPollState*>(state)->setLimit(max_size - used, what, max_size);
        return 0;
    }

    //! returns the size of the text of an HTTP/1.x header section read up to its end, without the empty line that
    //! ends it and the line end before it (qore#7491)
    /** The header ends with \c "\n\n" or \c "\n\r\n", where a CR can precede the first LF (see
        SocketRecvUntilBytesPollState::setHttpHeaderEnd())

        @param str the text read
        @param len the length of the text in bytes

        @return the size of the text without its end, or \a len if the text does not end as a header section ends
    */
    DLLLOCAL static size_t getHttpHeaderTextSize(const char* str, size_t len) {
        assert(str || !len);
        // the empty line
        size_t end;
        if (len >= 2 && str[len - 1] == '\n' && str[len - 2] == '\n') {
            end = len - 1;
        } else if (len >= 3 && str[len - 1] == '\n' && str[len - 2] == '\r' && str[len - 3] == '\n') {
            end = len - 2;
        } else {
            return len;
        }
        // the line end before it
        assert(end && str[end - 1] == '\n');
        --end;
        if (end && str[end - 1] == '\r') {
            --end;
        }
        return end;
    }

    //! returns the start of a line of HTTP text received, for the argument of an exception, with its non-printable
    //! bytes and backslashes escaped as \c "\xhh"
    /** The line is not given in the description of an exception, which a client checks for text of its own (such as
        for a closed connection, which is retried)

        @param str the start of the line
        @param len the length of the line in bytes, without its line end
    */
    DLLLOCAL static QoreStringNode* getHttpLineArg(const char* str, size_t len) {
        QoreStringNode* line = new QoreStringNode;
        static constexpr size_t MaxShown = 64;
        for (size_t i = 0; i < len && i < MaxShown; ++i) {
            unsigned char c = static_cast<unsigned char>(str[i]);
            if (c < 0x20 || c >= 0x7f || c == '\\') {
                line->sprintf("\\x%02x", static_cast<unsigned>(c));
            } else {
                line->concat(static_cast<char>(c));
            }
        }
        if (len > MaxShown) {
            line->concat("...");
        }
        return line;
    }

    //! raises an exception if HTTP header or trailer text received contains a NUL character
    /** HTTP header and trailer text is parsed as a C string, so a NUL character would cut it off; RFC 9110 does not
        allow a NUL character in a field name or value

        @param xsink for the exception
        @param str the text received
        @param len the length of the text in bytes
        @param err the error code of the exception
        @param what what the text is: \c "header" or \c "chunked body trailer"

        @return 0 if the text has no NUL character, -1 if an exception was raised
    */
    DLLLOCAL static int checkHttpHeaderNul(ExceptionSink* xsink, const char* str, size_t len, const char* err,
            const char* what) {
        assert(str || !len);
        const void* nul = len ? memchr(str, '\0', len) : nullptr;
        if (!nul) {
            return 0;
        }
        xsink->raiseException(err, "invalid HTTP %s received with a NUL character at byte offset %zu; an HTTP %s "
            "cannot contain NUL characters", what, static_cast<size_t>(static_cast<const char*>(nul) - str), what);
        return -1;
    }

    //! checks the lines of an HTTP header or trailer section as RFC 9112 requires
    /** - a CR is allowed only before the LF that ends a line; a bare CR is invalid (RFC 9112 section 2.2)
        - a field line has no control characters other than HTAB (RFC 9110 sections 5.1 and 5.5); the exception
          raised for one has the start of the line, with its non-printable bytes escaped, as its argument
        - a line may end with LF instead of CRLF (section 2.2), unless \a reject_bare_lf is true
        - a field line has a colon, the field name before it is not empty and has no whitespace, as between the name
          and the colon (sections 5 and 5.1)
        - a line that starts with whitespace is an obsolete line folding (section 5.2); it is refused if
          \a reject_obs_fold is true (a request), and is otherwise replaced in place with spaces; a whitespace line
          before the first field line is refused (section 2.2)

        The check ends at the first empty line, which ends the section; if \a end_at_empty_line is true, text after
        it is refused: the readers of a trailer section read its lines up to CRLF, and a parser that ended it at an
        earlier empty line would lose the text after it, which the sender meant as something else (the next message,
        or the rest of the section); the readers of a header end it at its first empty line, whatever its line ends
        (qore#7491), so no text follows it

        @param xsink for the exception
        @param str the text received, NUL-terminated; obsolete line foldings are replaced with spaces in it
        @param skip_start_line true if the text starts with the start line of a message, which is not a field line
        @param reject_obs_fold true to refuse an obsolete line folding, false to replace it with spaces
        @param err the error code of the exception
        @param what what the text is: \c "header" or \c "chunked body trailer"
        @param reject_bare_lf true to refuse a line that ends with LF alone
        @param end_at_empty_line true to refuse text after the first empty line

        @return 0 if the text is valid, -1 if an exception was raised
    */
    DLLLOCAL static int checkHttpFieldLines(ExceptionSink* xsink, char* str, bool skip_start_line, bool reject_obs_fold,
            const char* err, const char* what, bool reject_bare_lf = false, bool end_at_empty_line = false) {
        assert(str);
        bool first_field = true;
        bool start_line = skip_start_line;
        char* line = str;
        size_t count = 0;
        while (*line) {
            if (++count % 100 == 0 && qore_check_cancel(xsink, "HTTP field line check")) {
                return -1;
            }
            // a line ends with LF or CRLF; a CR anywhere else is a bare CR
            char* e = line;
            while (*e && *e != '\n') {
                if (*e == '\r' && e[1] != '\n') {
                    xsink->raiseException(err, "invalid HTTP %s received with a bare CR character at byte offset %zu; "
                        "a CR is allowed only before the LF that ends a line (RFC 9112 section 2.2)", what,
                        static_cast<size_t>(e - str));
                    return -1;
                }
                ++e;
            }
            char* le = (e > line && e[-1] == '\r') ? e - 1 : e;
            if (reject_bare_lf && *e == '\n' && le == e) {
                xsink->raiseException(err, "invalid HTTP %s received with a line that ends with a bare LF character "
                    "at byte offset %zu; a line must end with CRLF", what, static_cast<size_t>(e - str));
                return -1;
            }
            // an empty line ends the section
            if (le == line) {
                if (end_at_empty_line && *e && e[1]) {
                    xsink->raiseException(err, "invalid HTTP %s received with text after the empty line at byte "
                        "offset %zu that ends it", what, static_cast<size_t>(line - str));
                    return -1;
                }
                break;
            }
            if (!start_line) {
                // a field line has no control characters other than HTAB: a field value is made of visible
                // characters, SP, HTAB and obs-text (RFC 9110 section 5.5), and a field name of visible characters
                // (section 5.1); a CR before the LF that ends the line is not in it (qore#7491)
                for (const char* c = line; c < le; ++c) {
                    unsigned char uc = static_cast<unsigned char>(*c);
                    if ((uc < 0x20 && uc != '\t') || uc == 0x7f) {
                        xsink->raiseExceptionArg(err, getHttpLineArg(line, le - line), "invalid HTTP %s received "
                            "with the control character 0x%02x in a field line at byte offset %zu; a field line can "
                            "have no control characters other than HTAB (RFC 9110 section 5.5)", what,
                            static_cast<unsigned>(uc), static_cast<size_t>(c - str));
                        return -1;
                    }
                }
            }
            if (start_line) {
                start_line = false;
            } else if (*line == ' ' || *line == '\t') {
                if (first_field) {
                    xsink->raiseException(err, "invalid HTTP %s received with whitespace at the start of the first "
                        "field line at byte offset %zu (RFC 9112 section 2.2)", what,
                        static_cast<size_t>(line - str));
                    return -1;
                }
                if (reject_obs_fold) {
                    xsink->raiseException(err, "invalid HTTP %s received with an obsolete line folding at byte offset "
                        "%zu: a field line starts with whitespace (RFC 9112 section 5.2)", what,
                        static_cast<size_t>(line - str));
                    return -1;
                }
                // the line terminator before the folded line is replaced with spaces, so that the line continues the
                // value of the previous field line
                assert(line > str && line[-1] == '\n');
                line[-1] = ' ';
                if (line - 1 > str && line[-2] == '\r') {
                    line[-2] = ' ';
                }
            } else {
                const char* colon = static_cast<const char*>(memchr(line, ':', le - line));
                if (!colon) {
                    xsink->raiseException(err, "invalid HTTP %s received with a line without a colon at byte offset "
                        "%zu (RFC 9112 section 5)", what, static_cast<size_t>(line - str));
                    return -1;
                }
                if (colon == line) {
                    xsink->raiseException(err, "invalid HTTP %s received with an empty field name at byte offset %zu "
                        "(RFC 9112 section 5)", what, static_cast<size_t>(line - str));
                    return -1;
                }
                for (const char* n = line; n < colon; ++n) {
                    if (*n == ' ' || *n == '\t') {
                        xsink->raiseException(err, "invalid HTTP %s received with whitespace in the field name at "
                            "byte offset %zu (RFC 9112 section 5.1)", what, static_cast<size_t>(n - str));
                        return -1;
                    }
                }
                first_field = false;
            }
            if (!*e) {
                break;
            }
            line = e + 1;
        }
        return 0;
    }

    //! the framing that the \c Transfer-Encoding field of an HTTP/1.x message gives its body
    enum class HttpTransferCodingFraming {
        Chunked,        //!< the chunked transfer coding alone
        Invalid,        //!< the framing cannot be determined: chunked is not the final coding, is given more than once
                        //!< or with a parameter, or there is no coding
        Unsupported,    //!< a transfer coding other than chunked
        CloseDelimited, //!< a response whose final transfer coding is not chunked: its body ends when the
                        //!< connection is closed (RFC 9112 section 6.3)
    };

    //! returns the framing that the value of the \c Transfer-Encoding field of an HTTP/1.x message gives its body
    /** The field is a list of transfer codings, which can be given in more than one field line (\a te is then a list
        of the values of the lines); empty elements are ignored, and the codings are compared without the whitespace
        around them and without regard to case (RFC 9112 section 6.1, RFC 9110 section 5.6.1).  The chunked coding
        must be the final coding and must be applied once; it has no parameters (RFC 9112 section 7).  A message body
        with a coding other than chunked cannot be read, as the library implements no other transfer coding.

        A response is never refused, as RFC 9112 section 6.3 requires of a client: its body is chunked if its final
        coding is chunked without parameters (the codings before it are not decoded, and a repeated chunked coding,
        as some intermediaries repeat the field of the origin server, is taken once); any other response body is
        delimited by the end of the connection (\c CloseDelimited).

        @param te the value of the field: a string, or a list of strings
        @param desc set to why the framing is not \c Chunked
        @param response true for a response, false for a request
        @param only_chunked if not null, set to true if every coding of the field is the chunked coding

        @return the framing of the message body
    */
    DLLLOCAL static HttpTransferCodingFraming getHttpTransferCodingFraming(QoreValue te, std::string& desc,
            bool response, bool* only_chunked = nullptr) {
        // the codings, in order
        std::vector<std::string> codings;
        auto add_value = [&codings](QoreValue v) {
            QoreStringValueHelper str(v);
            const char* p = str->c_str();
            const char* end = p + str->size();
            while (p <= end) {
                const char* e = static_cast<const char*>(memchr(p, ',', end - p));
                if (!e) {
                    e = end;
                }
                const char* s = p;
                const char* t = e;
                while (s < t && (*s == ' ' || *s == '\t')) {
                    ++s;
                }
                while (t > s && (t[-1] == ' ' || t[-1] == '\t')) {
                    --t;
                }
                if (s < t) {
                    codings.emplace_back(s, t - s);
                }
                p = e + 1;
            }
        };
        if (te.getType() == NT_LIST) {
            ConstListIterator li(te.get<const QoreListNode>());
            while (li.next()) {
                add_value(li.getValue());
            }
        } else {
            add_value(te);
        }

        bool all_chunked = !codings.empty() && std::all_of(codings.begin(), codings.end(),
            [](const std::string& c) { return !qore_ascii_strcasecmp(c.c_str(), "chunked"); });
        if (only_chunked) {
            *only_chunked = all_chunked;
        }
        if (response) {
            if (!codings.empty() && !qore_ascii_strcasecmp(codings.back().c_str(), "chunked")) {
                return HttpTransferCodingFraming::Chunked;
            }
            desc = "the final transfer coding of the response is not chunked";
            return HttpTransferCodingFraming::CloseDelimited;
        }
        if (codings.empty()) {
            desc = "the Transfer-Encoding field has no transfer coding";
            return HttpTransferCodingFraming::Invalid;
        }
        const char* unsupported = nullptr;
        for (size_t i = 0, e = codings.size(); i < e; ++i) {
            const std::string& c = codings[i];
            // the name of the coding, without any parameters
            size_t n = c.find(';');
            std::string name = c.substr(0, n);
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
                name.pop_back();
            }
            if (!qore_ascii_strcasecmp(name.c_str(), "chunked")) {
                if (n != std::string::npos) {
                    desc = "the chunked transfer coding is given with a parameter";
                    return HttpTransferCodingFraming::Invalid;
                }
                if (i != e - 1) {
                    desc = "the chunked transfer coding is not the final transfer coding, or is given more than once";
                    return HttpTransferCodingFraming::Invalid;
                }
            } else if (!unsupported) {
                unsupported = c.c_str();
            }
        }
        if (unsupported) {
            desc = "the transfer coding \"";
            desc += unsupported;
            desc += "\" is not supported; only the chunked transfer coding is";
            return HttpTransferCodingFraming::Unsupported;
        }
        return HttpTransferCodingFraming::Chunked;
    }

    //! returns true if a response with the given \c Transfer-Encoding field value has a chunked body
    /** @see getHttpTransferCodingFraming()
    */
    DLLLOCAL static bool isHttpResponseBodyChunked(QoreValue te) {
        std::string desc;
        return !te.isNothing()
            && getHttpTransferCodingFraming(te, desc, true) == HttpTransferCodingFraming::Chunked;
    }

    //! checks how the body of an HTTP/1.x message is framed (RFC 9112 section 6), after its header was parsed
    /** A request with more than one \c Host field, or with a list in it, is refused with \c SOCKET-HTTP-ERROR
        (RFC 9112 section 3.2).  A request whose body cannot be framed as every other recipient would frame it is
        refused, so that the bytes that follow its header are never taken for another request:
        - a request with both \c Transfer-Encoding and \c Content-Length (RFC 9112 section 6.3): \c SOCKET-HTTP-ERROR
        - a \c Transfer-Encoding whose framing cannot be determined (chunked not the final coding, given more than
          once or with a parameter, or no coding): \c SOCKET-HTTP-ERROR
        - a \c Transfer-Encoding with a coding other than chunked: \c HTTP-UNSUPPORTED-TRANSFER-CODING

        A response is never refused for its \c Transfer-Encoding (RFC 9112 section 6.3): a response with the status
        1xx, 204 or 304 has no body; otherwise its body is chunked if its final coding is chunked, which overrides
        any \c Content-Length, and is delimited by the end of the connection if not.

        A message with a \c Transfer-Encoding of the chunked coding alone has its field given with the value
        \c "chunked" (also when it was received in another case, with whitespace or in more than one field line), so
        that every reader of the message finds the same framing; the \c "headers-raw" key of the information hash
        has the value received.  A connection that receives an HTTP/1.0 request with a \c Transfer-Encoding is closed
        after the request (RFC 9112 section 6.1).

        @return 0 if the message can be read, -1 if an exception was raised
    */
    DLLLOCAL int checkHttpMessageFraming(ExceptionSink* xsink, QoreHashNode& h, QoreHashNode& fields, int flags,
            bool& close) {
        // a request has one Host field, whose value is one host (RFC 9112 section 3.2): a server or an intermediary
        // that took another one than this one would apply the request to another target
        if (flags & CHF_REQUEST) {
            QoreValue host = fields.getKeyValue("host");
            if (host.getType() == NT_LIST) {
                xsink->raiseException("SOCKET-HTTP-ERROR", "invalid HTTP request header received with more than one "
                    "Host field (RFC 9112 section 3.2)");
                return -1;
            }
            if (host.getType() == NT_STRING) {
                QoreStringValueHelper str(host);
                if (strchr(str->c_str(), ',')) {
                    xsink->raiseException("SOCKET-HTTP-ERROR", "invalid HTTP request header received with a list "
                        "of hosts in the Host field (RFC 9112 section 3.2)");
                    return -1;
                }
            }
        }
        QoreValue te = fields.getKeyValue("transfer-encoding");
        if (te.isNothing()) {
            return 0;
        }
        bool request = flags & CHF_REQUEST;
        if (!request) {
            // a response with one of these statuses has no body, whatever its fields say
            int64 status = h.getKeyValue("status_code").getAsBigInt();
            if ((status >= 100 && status < 200) || status == 204 || status == 304) {
                return 0;
            }
        }
        if (request && !fields.getKeyValue("content-length").isNothing()) {
            xsink->raiseException("SOCKET-HTTP-ERROR", "invalid HTTP request header received with both "
                "Transfer-Encoding and Content-Length (RFC 9112 section 6.3)");
            return -1;
        }
        std::string desc;
        bool only_chunked = false;
        switch (getHttpTransferCodingFraming(te, desc, !request, &only_chunked)) {
            case HttpTransferCodingFraming::Invalid:
                xsink->raiseException("SOCKET-HTTP-ERROR", "invalid HTTP request header received: %s (RFC 9112 "
                    "section 6.3)", desc.c_str());
                return -1;
            case HttpTransferCodingFraming::Unsupported:
                xsink->raiseException("HTTP-UNSUPPORTED-TRANSFER-CODING", "HTTP request header received with an "
                    "unsupported Transfer-Encoding: %s (RFC 9112 section 6.1)", desc.c_str());
                return -1;
            case HttpTransferCodingFraming::CloseDelimited:
                // the body of the response ends when the connection is closed
                return 0;
            case HttpTransferCodingFraming::Chunked:
                break;
        }
        http_exp_chunked_body = true;
        // the value is given as "chunked", where it is given, if it has no other coding
        if (only_chunked) {
            bool normalized = false;
            if (te.getType() == NT_STRING) {
                // note: the value can be held in inline short string storage, which the value helper reads
                QoreStringValueHelper str(te);
                normalized = !strcmp(str->c_str(), "chunked");
            }
            if (!normalized) {
                fields.setKeyValue("transfer-encoding", new QoreStringNode("chunked"), nullptr);
                if (!h.getKeyValue("transfer-encoding").isNothing()) {
                    h.setKeyValue("transfer-encoding", new QoreStringNode("chunked"), nullptr);
                }
            }
        }
        // a recipient of an HTTP/1.0 message with a Transfer-Encoding closes the connection after it
        if (request && !(flags & CHF_HTTP11)) {
            close = true;
        }
        return 0;
    }

    //! checks the status line at the start of the header of an HTTP/1.x response (qore#7485)
    /** The line must be <tt>HTTP-version SP status-code [ SP [ reason-phrase ] ]</tt>:
        <tt>HTTP-version = "HTTP/" DIGIT "." DIGIT</tt>, a single space, a status code of exactly three digits in the
        range 100 - 599 (RFC 9110 section 15: other values are invalid), and either the end of the line or a space and
        a reason phrase of <tt>HTAB / SP / VCHAR / obs-text</tt>, which can be empty; nothing can precede the version,
        not even whitespace or an empty line.  The line ends with LF, which a CR can precede.  RFC 9112 section 4
        requires the space after the status code, but a line that ends right after the code is unambiguous, and is
        accepted, as other clients do, since servers send it.

        @param xsink for the \c SOCKET-HTTP-ERROR exception raised for an invalid status line
        @param str the header, which the first line of is checked

        @return 0 if the status line is valid, -1 if not, with an exception raised
    */
    DLLLOCAL static int checkHttpStatusLine(ExceptionSink* xsink, const char* str) {
        assert(str);
        const char* lf = strchr(str, '\n');
        size_t len = lf ? static_cast<size_t>(lf - str) : strlen(str);
        if (len && str[len - 1] == '\r') {
            --len;
        }
        // a line terminator or the end of the string is neither a digit nor a space, so each test below stops at the
        // end of a shorter line
        auto is_digit = [](char c) -> bool { return c >= '0' && c <= '9'; };
        const char* why = nullptr;
        if (strncmp(str, "HTTP/", 5) || !is_digit(str[5]) || str[6] != '.' || !is_digit(str[7]) || str[8] != ' ') {
            why = "it does not start with an HTTP version (\"HTTP/\" DIGIT \".\" DIGIT) followed by a space";
        } else if (!is_digit(str[9]) || !is_digit(str[10]) || !is_digit(str[11]) || len < 12
                || (len > 12 && str[12] != ' ')) {
            why = "the status code is not three digits followed by a space or the end of the line";
        } else {
            int code = (str[9] - '0') * 100 + (str[10] - '0') * 10 + (str[11] - '0');
            if (code < 100 || code > 599) {
                why = "the status code is not in the range 100 - 599";
            } else {
                for (size_t i = 13; i < len; ++i) {
                    unsigned char c = static_cast<unsigned char>(str[i]);
                    if ((c < 0x20 && c != '\t') || c == 0x7f) {
                        why = "the reason phrase has a control character";
                        break;
                    }
                }
            }
        }
        if (!why) {
            return 0;
        }
        // the start of the line is given in the argument of the exception, with its non-printable bytes escaped; it
        // is not given in the description, which a client checks for text of its own (such as for a closed
        // connection, which is retried)
        xsink->raiseExceptionArg("SOCKET-HTTP-ERROR", getHttpLineArg(str, len), "invalid HTTP response status line received: %s; "
            "expecting \"HTTP/<digit>.<digit> <status code 100 - 599> <reason phrase>\" (RFC 9112 section 4)", why);
        return -1;
    }

    //! processes a header string to a hash and raises socket events
    /** @param xsink for any exception raised
        @param hdr the header string
        @param info an optional hash for header information
        @param source the event source
        @param headers_raw_key the key of the fields with their original names in \a info
        @param expect_response true if the header must be that of a response, as an HTTP client reads (qore#7485): its
        first line is checked as a status line (see checkHttpStatusLine()) whatever it starts with; when false, a
        header that starts with \c "HTTP/" is a response, whose status line is checked alike, and any other is a request
    */
    DLLLOCAL QoreHashNode* processHttpHeaderString(ExceptionSink* xsink, QoreStringNodeHolder& hdr,
            QoreHashNode* info, int source, const char* headers_raw_key = "headers-raw",
            bool expect_response = false) {
        // the rest of a chunked body that was not read to its end would be taken for this header (issue 7417)
        if (checkHttpChunkedBodyFinished(xsink)) {
            return nullptr;
        }
        // the header is parsed as a C string, which a NUL character would end: the header lines after it, such as
        // Content-Length or Transfer-Encoding, would be lost silently, and the rest of the message read as the body
        // or as another message, so a header with a NUL character is refused
        if (checkHttpHeaderNul(xsink, hdr->c_str(), hdr->size(), "SOCKET-HTTP-ERROR", "header")) {
            return nullptr;
        }
        // the field lines are checked as RFC 9112 requires; an obsolete line folding is refused in a request and
        // replaced with spaces in a response, which a user agent must do (RFC 9112 section 5.2); the readers end a
        // header at its first empty line, where a line ends with LF, which a CR can precede (qore#7491); a line of a
        // response can end with LF, which a recipient may accept (RFC 9112 section 2.2), while a line of a request
        // that ends with a bare LF is refused (HttpServer answers 400 and closes the connection), as a server that
        // takes the end of a request where another recipient does not would let a request be smuggled; text after
        // the first empty line of any header is refused
        bool is_request = !expect_response && strncmp(hdr->c_str(), "HTTP/", 5) != 0;
        // the status line of a response is checked first (qore#7485): one that is not valid, such as one with other
        // data before it or a status code that is not three digits, would be read as a request line, or give a wrong
        // status code
        if (!is_request && checkHttpStatusLine(xsink, hdr->c_str())) {
            return nullptr;
        }
        if (checkHttpFieldLines(xsink, const_cast<char*>(hdr->c_str()), true, is_request, "SOCKET-HTTP-ERROR",
                "header", is_request, true)) {
            return nullptr;
        }
        const char* buf = hdr->c_str();
        char* p;
        // a line ends with LF, which a CR can precede (RFC 9112 section 2.2)
        if ((p = (char*)strchr(buf, '\n'))) {
            if (p > buf && p[-1] == '\r') {
                p[-1] = '\0';
            }
            *p = '\0';
            ++p;
        } else {
            // Header readers only pass strings that satisfy one of the above
            // conditions; an embedded 0 can still make these searches invalid.
            xsink->raiseException("SOCKET-HTTP-ERROR", "invalid header received with embedded nulls in "
                "Socket::readHTTPHeader()");
            return nullptr;
        }

        char* t1;
        if (!(t1 = (char*)strstr(buf, "HTTP/"))) {
            xsink->raiseExceptionArg("SOCKET-HTTP-ERROR", hdr.release(), "missing HTTP version string in "
                "first header line in Socket::readHTTPHeader()");
            return nullptr;
        }

        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

        // the whole status line or request line, taken before the request line is split into its parts below
        // (qore#9161): the "request-uri" key and the data event give the request line, as HTTPClient gives it
        bool emit_data_event = isEventDataEnabled();
        SimpleRefHolder<QoreStringNode> status_line((info || emit_data_event) ? new QoreStringNode(buf) : nullptr);

        // process header flags
        int flags = CHF_PROCESS;

        // HTTP protocol fields use the same encoding as the other header fields.
        // The socket encoding belongs to the previous body until Content-Type is parsed.
        // get version
        {
            QoreStringNode* hv = new QoreStringNode(t1 + 5, 3, QCS_DEFAULT);
            h->setKeyValue("http_version", hv, nullptr);
            if (*hv == "1.1") {
                flags |= CHF_HTTP11;
            }
        }

        // if we are getting a response
        // key for info if applicable
        const char* info_key;
        if (t1 == buf) {
            char* t2 = (char*)strchr(buf + 8, ' ');
            if (t2) {
                t2++;
                if (qore_isdigit(*(t2))) {
                    h->setKeyValue("status_code", atoi(t2), nullptr);
                    if (strlen(t2) > 4) {
                        // a reason phrase can have obs-text (RFC 9112 section 4), given in ISO-8859-1 (qore#6554)
                        h->setKeyValue("status_message", qore_http_field_value_string(t2 + 4, strlen(t2 + 4)),
                            nullptr);
                    }
                }
            }
            // write the status line as the "response-uri" key in the info hash if present
            // NOTE: this is not a URI, so the name is not really appropriate
            info_key = "response-uri";
        } else { // get method and path
            char* t2 = (char*)strchr(buf, ' ');
            if (t2) {
                *t2 = '\0';
                h->setKeyValue("method", new QoreStringNode(buf), nullptr);
                t2++;
                t1 = strchr(t2, ' ');
                if (t1) {
                    *t1 = '\0';
                    //printd(5, "found path '%s'\n", t2);
                    // the path is returned as-is with no decodings - use decode_url() to decode
                    h->setKeyValue("path", new QoreStringNode(t2, QCS_DEFAULT), nullptr);
                }
            }
            info_key = "request-uri";
            flags |= CHF_REQUEST;
        }

        // write status line or request line to the info hash and raise a data event if applicable
        if (status_line) {
            if (emit_data_event) {
                do_data_event_intern(QORE_EVENT_SOCKET_DATA_READ, source, **status_line);
            }
            if (info) {
                info->setKeyValue(info_key, status_line.release(), nullptr);
            }
        }

        // every header field is given under "headers", and at the top level too unless the placement is turned off
        // (qore#6761)
        QoreHashNode* fields = new QoreHashNode(autoTypeInfo);
        h->setKeyValue("headers", fields, nullptr);
        bool close = convertHeaderToHash(*h, p, flags, info, nullptr, headers_raw_key, fields,
            http_fields_at_top_level.load(std::memory_order_relaxed));
        // the framing of the body is checked once the fields are known (RFC 9112 section 6)
        if (checkHttpMessageFraming(xsink, **h, *fields, flags, close)) {
            return nullptr;
        }
        do_read_http_header(QORE_EVENT_HTTP_MESSAGE_RECEIVED, *h, source);

        // process header info
        if ((flags & CHF_REQUEST) && info) {
            info->setKeyValue("close", close, 0);
        }

        return h.release();
    }

    // info must be already referenced for the assignment, if present
    DLLLOCAL int runHeaderCallback(ExceptionSink* xsink, const char* cname, const char* mname,
            const ResolvedCallReferenceNode& callback, QoreThreadLock* l, const QoreHashNode* hdr, QoreHashNode* info,
            bool send_aborted = false, QoreObject* obj = nullptr) {
        assert(xsink);
        assert(obj);
        // the reference to info that the caller gives is held until the callback's hash has it: memory that cannot
        // be allocated (std::bad_alloc) before then releases it (qore#8772)
        ReferenceHolder<QoreHashNode> info_holder(info, xsink);
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
        arg->setKeyValue("hdr", hdr ? hdr->refSelf() : nullptr, xsink);
        arg->setKeyValue("info", info_holder.release(), xsink);
        if (obj)
            arg->setKeyValue("obj", obj->refSelf(), xsink);
        arg->setKeyValue("send_aborted", send_aborted, xsink);
        args->push(arg.release(), nullptr);

        ValueHolder rv(xsink);
        return runCallback(xsink, cname, mname, rv, callback, l, *args);
    }

    DLLLOCAL int runTrailerCallback(ExceptionSink* xsink, const char* cname, const char* mname,
            const ResolvedCallReferenceNode& callback, QoreThreadLock* l, ReferenceHolder<QoreHashNode>& hdr) {
        ValueHolder rv(xsink);
        if (runCallback(xsink, cname, mname, rv, callback, l, nullptr))
            return -1;

        switch (rv->getType()) {
            case NT_NOTHING:
                break;
            case NT_HASH: {
                hdr = rv.releaseAs<QoreHashNode>();
                break;
            }
            default:
                xsink->raiseException("HTTP-TRAILER-ERROR", "chunked callback returned type '%s'; expecting 'hash' "
                    "or 'NOTHING'", rv->getTypeName());
                return -1;
        }
        return 0;
    }

    DLLLOCAL int runDataCallback(ExceptionSink* xsink, const char* cname, const char* mname,
            const ResolvedCallReferenceNode& callback, QoreThreadLock* l, const AbstractQoreNode* data, bool chunked) {
        assert(xsink);
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
        arg->setKeyValue("data", data->realCopy(), xsink);
        arg->setKeyValue("chunked", chunked, xsink);
        args->push(arg.release(), nullptr);

        ValueHolder rv(xsink);
        return runCallback(xsink, cname, mname, rv, callback, l, *args);
    }

    DLLLOCAL int runCallback(ExceptionSink* xsink, const char* cname, const char* mname, ValueHolder& res,
            const ResolvedCallReferenceNode& callback, QoreThreadLock* l, const QoreListNode* args = nullptr) {
        assert(xsink);
        // Callback time is included in socket performance measurement.

        // unlock and execute callback
        {
            AutoUnlocker al(l);
            res = callback.invoke(args, xsink);
        }

        // check exception and socket status
        assert(xsink);
        return *xsink ? -1 : 0;
    }

    DLLLOCAL void getSendHttpMessageHeaders(QoreString& hdr, QoreHashNode* info, const char* method, const char* path,
            const char* http_version, const QoreHashNode* headers, size_t size, int source) {
        // prepare header string
        hdr.sprintf("%s %s HTTP/%s", method, path && path[0] ? path : "/", http_version);

        // write request-uri key if info hash is non-null
        if (info) {
            info->setKeyValue("request-uri", new QoreStringNode(hdr), nullptr);
        }

        // issue #4983: do not sent a "Content-Length: 0" header with GET, HEAD, and TRACE requests
        bool addsize = strcmp(method, "GET") && strcmp(method, "HEAD") && strcmp(method, "TRACE");
        getSendHttpMessageHeadersCommon(hdr, info, headers, size, source, addsize);
    }

    DLLLOCAL void getSendHttpMessageHeadersCommon(QoreString& hdr, QoreHashNode* info, const QoreHashNode* headers,
            size_t size, int source, bool addsize = true, bool add_chunked = false) {
        // send event
        do_send_http_message_event(hdr, headers, source);

        // add headers
        hdr.concat("\r\n");
        // insert headers
        do_headers(hdr, headers, size, addsize, add_chunked);
    }

    DLLLOCAL static void do_accept_encoding(char* t, QoreHashNode& info) {
        ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), 0);

        char* a = t;
        bool ok = true;
        while (*a) {
            if (ok) {
                ok = false;
                SimpleRefHolder<QoreStringNode> str(new QoreStringNode);
                while (*a && *a != ';' && *a != ',')
                    str->concat(*(a++));
                str->trim();
                if (!str->empty())
                    l->push(str.release(), nullptr);
                continue;
            }
            else if (*a == ',')
                ok = true;

            ++a;
        }

        if (!l->empty())
            info.setKeyValue("accept-encoding", l.release(), 0);
    }

    DLLLOCAL bool do_accept_charset(const char* t, QoreHashNode& info) {
        // the rule that the HTTP/2 and HTTP/3 servers apply too (qore_get_http_accept_charset(), qore#6333)
        std::string ac = qore_get_http_accept_charset(t);
        if (ac.empty()) {
            return false;
        }
        info.setKeyValue("accept-charset", new QoreStringNode(ac.c_str(), ac.size(), QCS_DEFAULT), 0);
        return true;
    }

    //! Adds a field value to a hash of fields: a field that is given more than once becomes a list of its values
    DLLLOCAL static void addHttpField(QoreHashNode& h, const char* name, QoreValue val) {
        // the value is released if memory for its member or its list cannot be allocated (qore#7763)
        ValueHolder holder(val, nullptr);
        hash_assignment_priv ha(h, name);
        if (!(*ha).isNothing()) {
            QoreListNode* l;
            if ((*ha).getType() == NT_LIST) {
                l = (*ha).get<QoreListNode>();
            } else {
                l = new QoreListNode(autoTypeInfo);
                l->push(ha.swap(l), nullptr);
            }
            l->push(holder.release(), nullptr);
        } else {
            ha.assign(holder.release(), nullptr);
        }
    }

    //! Parses the field lines of a header or of the trailer section of a chunked body into a hash
    /** @param h the hash of the message: the fields are given at its top level if \a top_level is true (deprecated),
        except a field whose name is a key of the reader (qore_http_is_reserved_field_name()), which is given only in
        \a fields; without \a fields, every field is given in \a h (a hash of fields only)
        @param fields if not null, every field is given here (the \c "headers" or \c "trailers" key of the message)
        @param top_level true to give the fields at the top level of \a h as well

        @return true if the connection should be closed, false if not
    */
    DLLLOCAL bool convertHeaderToHash(QoreHashNode* h, char* p, int flags = 0, QoreHashNode* info = nullptr,
            bool* chunked = nullptr, const char* headers_raw_key = "headers-raw", QoreHashNode* fields = nullptr,
            bool top_level = true) {
        bool close = !(flags & CHF_HTTP11);
        // socket encoding
        const char* senc = nullptr;
        // accept-charset
        bool acceptcharset = false;
        // the values of the Accept-Charset field lines, combined into one list (RFC 9110 section 5.3; qore#6445)
        std::string accept_charset_list;
        bool have_accept_charset = false;

        QoreHashNode* raw_hdr = nullptr;
        if (info) {
            info->setKeyValue(headers_raw_key, raw_hdr = new QoreHashNode(autoTypeInfo), nullptr);
        }

        // raw key for setting raw headers
        std::string raw_key;

        while (*p) {
            char* buf = p;

            // a line ends with LF, which a CR can precede (RFC 9112 section 2.2); the lines have been checked with
            // checkHttpFieldLines(), so there is no other CR
            if ((p = strchr(buf, '\n'))) {
                if (p > buf && p[-1] == '\r') {
                    p[-1] = '\0';
                }
                *p = '\0';
                p++;
            } else {
                break;
            }
            char* t = strchr(buf, ':');
            if (!t)
                break;
            *t = '\0';
            t++;
            while (t && qore_isblank(*t))
                t++;
            if (raw_hdr) {
                raw_key = buf;
            }
            // the name is lowered as ASCII, whatever the locale of the process (strtolower() depends on it)
            for (char* lc = buf; *lc; ++lc) {
                *lc = static_cast<char>(qore_ascii_tolower(static_cast<unsigned char>(*lc)));
            }
            //printd(5, "setting %s = '%s'\n", buf, t);

            // a field name is a token (RFC 9110 section 5.1), which has no byte above 0x7f; a request with another
            // name is answered with 400 by HttpServer (qore#6554)
            if ((flags & CHF_REQUEST) && info) {
                for (const char* n = buf; *n; ++n) {
                    if (static_cast<unsigned char>(*n) > 0x7f) {
                        info->setKeyValue("invalid-field-name", true, nullptr);
                        break;
                    }
                }
            }

            // a field value that is not valid UTF-8 is obs-text, given in ISO-8859-1 (qore#6554)
            ReferenceHolder<> val(qore_http_field_value_string(t, strlen(t)), nullptr);

            if (flags & CHF_PROCESS) {
                if (!strcmp(buf, "connection")) {
                    if (flags & CHF_HTTP11) {
                        if (qore_ascii_strcasestr(t, "close"))
                            close = true;
                    } else {
                        if (qore_ascii_strcasestr(t, "keep-alive"))
                            close = false;
                    }
                } else if (!strcmp(buf, "content-type")) {
                    // the character set and the media type, which the HTTP/2 and HTTP/3 servers report in the same
                    // way (qore_get_http_content_type_info(), qore#6318)
                    QoreHttpContentTypeInfo cti = qore_get_http_content_type_info(t,
                        QEM.findCreate(assume_http_encoding_resolved.c_str()));
                    setEncoding(cti.enc);
                    senc = cti.enc->getCode();
                    if (info) {
                        info->setKeyValue("charset", new QoreStringNode(cti.charset.c_str(), cti.charset.size(),
                            QCS_DEFAULT), nullptr);
                        if (cti.has_body_content_type) {
                            info->setKeyValue("body-content-type", new QoreStringNode(cti.body_content_type.c_str(),
                                cti.body_content_type.size(), QCS_DEFAULT), nullptr);
                        }
                    }
                } else if (chunked && !strcmp(buf, "transfer-encoding") && !qore_ascii_strcasecmp(t, "chunked")) {
                    *chunked = true;
                } else if (info) {
                    if (!strcmp(buf, "accept-charset")) {
                        // the rule is applied to the combined list when all lines have been read
                        if (have_accept_charset) {
                            accept_charset_list += ", ";
                        }
                        accept_charset_list += t;
                        have_accept_charset = true;
                    } else if ((flags & CHF_REQUEST) && !strcmp(buf, "accept-encoding")) {
                        do_accept_encoding(t, *info);
                    }
                }
            }

            ReferenceHolder<> val_copy(nullptr);
            if (raw_hdr && val) {
                val_copy = val->realCopy();
            }

            if (!fields) {
                // a hash of fields only
                addHttpField(*h, buf, val.release());
            } else {
                // a field never replaces a key of the reader (qore#6761, qore#6811)
                // the value is shared by both hashes; a value is copied when it is changed
                if (top_level && !qore_http_is_reserved_field_name(buf)) {
                    addHttpField(*h, buf, val->refSelf());
                }
                addHttpField(*fields, buf, val.release());
            }

            // set raw headers if applicable
            if (raw_hdr) {
                hash_assignment_priv ha(*raw_hdr, raw_key);
                if (!(*ha).isNothing()) {
                    QoreListNode* l;
                    if ((*ha).getType() == NT_LIST) {
                        l = (*ha).get<QoreListNode>();
                    } else {
                        l = new QoreListNode(autoTypeInfo);
                        l->push(ha.swap(l), nullptr);
                    }
                    l->push(val_copy.release(), nullptr);
                } else // otherwise set header normally
                    ha.assign(val_copy.release(), nullptr);
            }
        }

        if ((flags & CHF_PROCESS)) {
            if (!senc) {
                setEncoding(QEM.findCreate(assume_http_encoding_resolved.c_str()));
            }
            if (info && have_accept_charset) {
                acceptcharset = do_accept_charset(accept_charset_list.c_str(), *info);
            }
            // according to RFC-2616 section 14.2, "If no Accept-Charset header is present, the default is that any
            // character set is acceptable" so we will use utf-8
            if (info && !acceptcharset) {
                info->setKeyValue("accept-charset", new QoreStringNode("utf8"), nullptr);
            }
        }

        return close;
    }

    DLLLOCAL void clearWarningQueue(ExceptionSink* xsink) {
        Queue* old_queue = nullptr;
        QoreValue old_arg;
        {
            AutoLocker al(warning_queue_m);
            old_queue = warn_queue;
            old_arg = warn_callback_arg;
            warn_queue = nullptr;
            warn_callback_arg = QoreValue();
            tl_warning_us.store(0, std::memory_order_relaxed);
            tp_warning_bs.store(0.0, std::memory_order_relaxed);
            tp_us_min.store(0, std::memory_order_relaxed);
        }
        if (old_arg) {
            old_arg.discard(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

    DLLLOCAL void setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq, QoreValue arg,
            int64 min_ms = 1000) {
        ReferenceHolder<Queue> qholder(wq, xsink);
        ValueHolder holder(arg, xsink);
        if (warning_ms <= 0 && warning_bs <= 0) {
            xsink->raiseException("SOCKET-SETWARNINGQUEUE-ERROR", "Socket::setWarningQueue() at least one of warning "
                "ms argument: " QLLD " and warning B/s argument: " QLLD " must be greater than zero; to clear, call "\
                "Socket::clearWarningQueue() with no arguments", warning_ms, warning_bs);
            return;
        }

        if (warning_ms < 0)
            warning_ms = 0;
        if (warning_bs < 0)
            warning_bs = 0;

        Queue* old_queue = nullptr;
        QoreValue old_arg;
        {
            AutoLocker al(warning_queue_m);
            old_queue = warn_queue;
            old_arg = warn_callback_arg;
            warn_queue = qholder.release();
            warn_callback_arg = holder.release();
            auto clamp_ms_us = [](int64 ms) -> int64 {
                if (ms > INT64_MAX / 1000) {
                    return INT64_MAX;
                }
                if (ms < INT64_MIN / 1000) {
                    return INT64_MIN;
                }
                return ms * 1000;
            };
            tl_warning_us.store(clamp_ms_us(warning_ms), std::memory_order_relaxed);
            tp_warning_bs.store((double)warning_bs, std::memory_order_relaxed);
            tp_us_min.store(clamp_ms_us(min_ms), std::memory_order_relaxed);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
        old_arg.discard(xsink);
    }

    DLLLOCAL void swapWarningQueueState(qore_socket_private& s) {
        if (&s == this) {
            return;
        }

        qore_socket_private* first;
        qore_socket_private* second;
        if (std::less<qore_socket_private*>()(this, &s)) {
            first = this;
            second = &s;
        } else {
            first = &s;
            second = this;
        }

        AutoLocker al(first->warning_queue_m);
        AutoLocker bl(second->warning_queue_m);

        std::swap(warn_queue, s.warn_queue);
        std::swap(warn_callback_arg, s.warn_callback_arg);

        int64 tl = tl_warning_us.load(std::memory_order_relaxed);
        tl_warning_us.store(s.tl_warning_us.load(std::memory_order_relaxed), std::memory_order_relaxed);
        s.tl_warning_us.store(tl, std::memory_order_relaxed);

        double tp = tp_warning_bs.load(std::memory_order_relaxed);
        tp_warning_bs.store(s.tp_warning_bs.load(std::memory_order_relaxed), std::memory_order_relaxed);
        s.tp_warning_bs.store(tp, std::memory_order_relaxed);

        int64 min_us = tp_us_min.load(std::memory_order_relaxed);
        tp_us_min.store(s.tp_us_min.load(std::memory_order_relaxed), std::memory_order_relaxed);
        s.tp_us_min.store(min_us, std::memory_order_relaxed);
    }

    DLLLOCAL void getUsageInfo(QoreHashNode& h, qore_socket_private& s) const {
        {
            AutoLocker al(warning_queue_m);
            if (warn_queue) {
                h.setKeyValue("arg", warn_callback_arg.refSelf(), 0);
                h.setKeyValue("timeout", tl_warning_us.load(std::memory_order_relaxed), 0);
                h.setKeyValue("min_throughput", (int64)tp_warning_bs.load(std::memory_order_relaxed), 0);
                h.setKeyValue("min_throughput_us", tp_us_min.load(std::memory_order_relaxed), 0);
            }
        }

        h.setKeyValue("bytes_sent", tp_bytes_sent.load(std::memory_order_relaxed)
            + s.tp_bytes_sent.load(std::memory_order_relaxed), 0);
        h.setKeyValue("bytes_recv", tp_bytes_recv.load(std::memory_order_relaxed)
            + s.tp_bytes_recv.load(std::memory_order_relaxed), 0);
        h.setKeyValue("us_sent", tp_us_sent.load(std::memory_order_relaxed)
            + s.tp_us_sent.load(std::memory_order_relaxed), 0);
        h.setKeyValue("us_recv", tp_us_recv.load(std::memory_order_relaxed)
            + s.tp_us_recv.load(std::memory_order_relaxed), 0);
    }

    DLLLOCAL void getUsageInfo(QoreHashNode& h) const {
        {
            AutoLocker al(warning_queue_m);
            if (warn_queue) {
                h.setKeyValue("arg", warn_callback_arg.refSelf(), 0);
                h.setKeyValue("timeout", tl_warning_us.load(std::memory_order_relaxed), 0);
                h.setKeyValue("min_throughput", (int64)tp_warning_bs.load(std::memory_order_relaxed), 0);
                h.setKeyValue("min_throughput_us", tp_us_min.load(std::memory_order_relaxed), 0);
            }
        }

        h.setKeyValue("bytes_sent", tp_bytes_sent.load(std::memory_order_relaxed), 0);
        h.setKeyValue("bytes_recv", tp_bytes_recv.load(std::memory_order_relaxed), 0);
        h.setKeyValue("us_sent", tp_us_sent.load(std::memory_order_relaxed), 0);
        h.setKeyValue("us_recv", tp_us_recv.load(std::memory_order_relaxed), 0);
    }

    DLLLOCAL QoreHashNode* getUsageInfo() const {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        getUsageInfo(**h);
        return h.release();
    }

    DLLLOCAL void clearStats() {
        tp_bytes_sent.store(0, std::memory_order_relaxed);
        tp_bytes_recv.store(0, std::memory_order_relaxed);
        tp_us_sent.store(0, std::memory_order_relaxed);
        tp_us_recv.store(0, std::memory_order_relaxed);
    }

    //! Atomically reads the 4 transfer counters without allocating a QoreHashNode or touching user warn_callback_arg
    DLLLOCAL void readTransferStats(int64& bytes_sent, int64& bytes_recv, int64& us_sent, int64& us_recv) const {
        bytes_sent = tp_bytes_sent.load(std::memory_order_relaxed);
        bytes_recv = tp_bytes_recv.load(std::memory_order_relaxed);
        us_sent = tp_us_sent.load(std::memory_order_relaxed);
        us_recv = tp_us_recv.load(std::memory_order_relaxed);
    }

    //! Atomically exchanges (reads and zeroes) the 4 transfer counters for folding into a parent client
    DLLLOCAL void takeTransferStats(int64& bytes_sent, int64& bytes_recv, int64& us_sent, int64& us_recv) {
        bytes_sent = tp_bytes_sent.exchange(0, std::memory_order_relaxed);
        bytes_recv = tp_bytes_recv.exchange(0, std::memory_order_relaxed);
        us_sent = tp_us_sent.exchange(0, std::memory_order_relaxed);
        us_recv = tp_us_recv.exchange(0, std::memory_order_relaxed);
    }

    DLLLOCAL void doTimeoutWarning(const char* op, int64 dt) {
        AutoLocker al(warning_queue_m);
        if (!warn_queue) {
            return;
        }
        int64 warning_us = tl_warning_us.load(std::memory_order_relaxed);
        if (!warning_us || dt < warning_us) {
            return;
        }

        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

        h->setKeyValue("type", new QoreStringNode("SOCKET-OPERATION-WARNING"), 0);
        h->setKeyValue("operation", new QoreStringNode(op), 0);
        h->setKeyValue("us", dt, 0);
        h->setKeyValue("timeout", warning_us, 0);
        if (warn_callback_arg)
            h->setKeyValue("arg", warn_callback_arg.refSelf(), 0);

        warn_queue->pushAndTakeRef(h.release());
    }

    DLLLOCAL void doThroughputWarning(bool send, int64 bytes, int64 dt, double bs) {
        AutoLocker al(warning_queue_m);
        if (!warn_queue) {
            return;
        }
        double warning_bs = tp_warning_bs.load(std::memory_order_relaxed);
        if (!warning_bs || bs > warning_bs || dt < tp_us_min.load(std::memory_order_relaxed)) {
            return;
        }

        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

        h->setKeyValue("type", new QoreStringNode("SOCKET-THROUGHPUT-WARNING"), 0);
        h->setKeyValue("dir", new QoreStringNode(send ? "send" : "recv"), 0);
        h->setKeyValue("bytes", bytes, 0);
        h->setKeyValue("us", dt, 0);
        h->setKeyValue("bytes_sec", bs, 0);
        h->setKeyValue("threshold", (int64)warning_bs, 0);
        if (warn_callback_arg)
            h->setKeyValue("arg", warn_callback_arg.refSelf(), 0);

        warn_queue->pushAndTakeRef(h.release());
    }

    //! Records an operation duration and emits SOCKET-OPERATION-WARNING if dt >= tl_warning_us
    DLLLOCAL void recordOperationWarning(const char* op, int64 dt) {
        int64 warning_us = tl_warning_us.load(std::memory_order_relaxed);
        if (warning_us > 0 && dt >= warning_us) {
            doTimeoutWarning(op, dt);
        }
    }

    //! Records a transfer (send/recv): emits operation warning regardless of size, updates usage stats for bytes > 0,
    //! and emits throughput warning only when bytes >= DEFAULT_SOCKET_MIN_THRESHOLD_BYTES
    DLLLOCAL void recordTransfer(bool send, int64 bytes, int64 dt) {
        recordOperationWarning(send ? "send" : "recv", dt);

        if (bytes <= 0) {
            return;
        }

        if (send) {
            tp_bytes_sent.fetch_add(bytes, std::memory_order_relaxed);
            tp_us_sent.fetch_add(dt, std::memory_order_relaxed);
        } else {
            tp_bytes_recv.fetch_add(bytes, std::memory_order_relaxed);
            tp_us_recv.fetch_add(dt, std::memory_order_relaxed);
        }

        if (bytes < DEFAULT_SOCKET_MIN_THRESHOLD_BYTES) {
            return;
        }

        double warning_bs = tp_warning_bs.load(std::memory_order_relaxed);
        if (warning_bs <= 0.0 || dt <= 0 || dt < tp_us_min.load(std::memory_order_relaxed)) {
            return;
        }

        double bs = (double)bytes / ((double)dt / (double)1000000.0);
        if (bs <= warning_bs) {
            doThroughputWarning(send, bytes, dt, bs);
        }
    }

    DLLLOCAL void beginConnectScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_connect_op.begin(owner);
    }

    DLLLOCAL void finishConnectScope(const void* owner) {
        int64 bytes = 0;
        int64 dt = 0;
        bool emit;
        {
            AutoLocker al(op_scope_m);
            emit = active_connect_op.finish(owner, 0, bytes, dt);
        }
        if (emit) {
            recordOperationWarning("connect", dt);
        }
    }

    DLLLOCAL void cancelConnectScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_connect_op.cancel(owner);
    }

    DLLLOCAL void beginSendScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_send_op.begin(owner);
    }

    DLLLOCAL void finishSendScope(const void* owner, int64 extra_bytes) {
        int64 bytes = 0;
        int64 dt = 0;
        bool emit;
        {
            AutoLocker al(op_scope_m);
            emit = active_send_op.finish(owner, extra_bytes, bytes, dt);
        }
        if (emit) {
            recordTransfer(true, bytes, dt);
        }
    }

    DLLLOCAL void cancelSendScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_send_op.cancel(owner);
    }

    DLLLOCAL void beginRecvScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_recv_op.begin(owner);
    }

    DLLLOCAL void addRecvScopeBytes(int64 extra_bytes) {
        if (extra_bytes <= 0) {
            return;
        }
        AutoLocker al(op_scope_m);
        if (active_recv_op.depth > 0) {
            active_recv_op.bytes += extra_bytes;
        }
    }

    DLLLOCAL void finishRecvScope(const void* owner, int64 extra_bytes) {
        int64 bytes = 0;
        int64 dt = 0;
        bool emit;
        {
            AutoLocker al(op_scope_m);
            emit = active_recv_op.finish(owner, extra_bytes, bytes, dt);
        }
        if (emit) {
            recordTransfer(false, bytes, dt);
        }
    }

    DLLLOCAL void cancelRecvScope(const void* owner) {
        AutoLocker al(op_scope_m);
        active_recv_op.cancel(owner);
    }

    DLLLOCAL void cancelAllOpScopes(const void* owner) {
        AutoLocker al(op_scope_m);
        active_connect_op.cancel(owner);
        active_send_op.cancel(owner);
        active_recv_op.cancel(owner);
    }

    DLLLOCAL bool pendingHttpChunkedBody() const {
        return http_exp_chunked_body && sock != QORE_INVALID_SOCKET;
    }

    //! Called when the read of a chunked body starts: the body is no longer pending, and it is unfinished until
    //! the read reaches its end (finishHttpChunkedBodyRead())
    DLLLOCAL void startHttpChunkedBodyRead() {
        if (http_exp_chunked_body) {
            http_exp_chunked_body = false;
        }
        http_chunked_body_unfinished = true;
    }

    //! Called when the read of a chunked body has read the end of the body (the last chunk and the trailer section)
    DLLLOCAL void finishHttpChunkedBodyRead() {
        if (http_chunked_body_unfinished) {
            http_chunked_body_unfinished = false;
        }
    }

    //! Returns true if the read of a chunked body started on the connection and stopped before the end of the body
    DLLLOCAL bool unfinishedHttpChunkedBody() const {
        return http_chunked_body_unfinished && sock != QORE_INVALID_SOCKET;
    }

    //! Raises an exception and returns -1 if a header cannot be read, because a chunked body read on the connection
    //! stopped before its end: the rest of the body would be taken for the header (issue 7417)
    DLLLOCAL int checkHttpChunkedBodyFinished(ExceptionSink* xsink) const {
        if (!http_chunked_body_unfinished) {
            return 0;
        }
        xsink->raiseException("SOCKET-HTTP-ERROR", "cannot read an HTTP header: the read of a chunked message body "
            "on this connection stopped before the end of the body, whose rest cannot be told apart from the next "
            "message; the connection must be closed");
        return -1;
    }

    //! Returns the size of a line of a chunked body read up to its line end, without the line end
    /** Exactly one line end is removed (CRLF, or a bare LF), so that every reader of a chunked body takes a line in
        the same way: any other CR or LF stays in the line, where it is refused (issue 7417)
    */
    DLLLOCAL static size_t httpLinePayloadSize(const char* str, size_t len) {
        if (len >= 2 && str[len - 2] == '\r' && str[len - 1] == '\n') {
            return len - 2;
        }
        if (len && str[len - 1] == '\n') {
            return len - 1;
        }
        return len;
    }

    //! Parses the size of a chunk from its chunk size line without the line end (RFC 9112 section 7.1)
    /** The size is one or more hexadecimal digits, which whitespace and a chunk extension can follow; any other
        value is refused, as a reader that took it otherwise than the sender's other readers would find the end of
        the chunk elsewhere (issue 7417)

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int parseHttpChunkSize(const char* line, size_t len, int64_t& chunk_size, ExceptionSink* xsink) {
        size_t i = 0;
        // whitespace around the size is tolerated, as it cannot change the size
        while (i < len && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        size_t start = i;
        uint64_t size = 0;
        // the largest size whose chunk can be read with its line end
        const uint64_t max_size = static_cast<uint64_t>(std::numeric_limits<ssize_t>::max() - 2);
        bool overflow = false;
        for (; i < len; ++i) {
            int v;
            char c = line[i];
            if (c >= '0' && c <= '9') {
                v = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                v = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                v = c - 'A' + 10;
            } else {
                break;
            }
            if (size > (max_size >> 4)) {
                overflow = true;
            } else {
                size = (size << 4) | static_cast<uint64_t>(v);
            }
        }
        size_t digits = i - start;
        // bad whitespace before a chunk extension (RFC 9112 section 7.1.1)
        while (i < len && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (!digits || (i < len && line[i] != ';')) {
            if (!len || (!digits && i == len)) {
                xsink->raiseException("READ-HTTP-CHUNK-ERROR", "empty value given for chunk size");
            } else {
                // the line can be a part of a body: the message gives its length
                xsink->raiseException("READ-HTTP-CHUNK-ERROR", "invalid value given for chunk size (%zu bytes)", len);
            }
            return -1;
        }
        if (overflow || size > max_size) {
            // the digits can be a part of a body: the message gives their number
            xsink->raiseException("READ-HTTP-CHUNK-ERROR",
                "chunk size (%zu bytes) exceeds the maximum supported size", digits);
            return -1;
        }
        chunk_size = static_cast<int64_t>(size);
        return 0;
    }

    //! Advances the TLS state generation; called after every change of the TLS state (see @ref tls_state_gen)
    DLLLOCAL void advanceTlsStateGen() {
        tls_state_gen.fetch_add(1, std::memory_order_acq_rel);
    }

    //! Reads the cipher name and version of the TLS connection and caches them for other threads
    /** Called where the TLS connection may be used: on the socket's I/O thread.
    */
    DLLLOCAL void cacheTlsCipher() {
        // the generation is read first: a change of the TLS state while the cipher is read advances it, so the
        // values cached here are not used
        uint64_t gen = tls_state_gen.load(std::memory_order_acquire);
        SslRef s = getSsl();
        const char* name = s ? s->getCipherName() : nullptr;
        const char* version = s ? s->getCipherVersion() : nullptr;
        AutoLocker al(tls_state_cache_m);
        tls_cipher_gen = gen;
        tls_cipher_name_set = name != nullptr;
        tls_cipher_name = name ? name : "";
        tls_cipher_version_set = version != nullptr;
        tls_cipher_version = version ? version : "";
    }

    //! Returns the cached cipher name or version if they were cached in the current TLS state
    /** @param version true for the cipher version, false for the cipher name
        @param found set to true if the cached values belong to the current TLS state

        @return a new string with the value, or nullptr if the connection has none or \a found is false
    */
    DLLLOCAL QoreStringNode* getCachedTlsCipher(bool version, bool& found) const {
        uint64_t gen = tls_state_gen.load(std::memory_order_acquire);
        AutoLocker al(tls_state_cache_m);
        found = tls_cipher_gen == gen;
        if (!found) {
            return nullptr;
        }
        if (version) {
            return tls_cipher_version_set ? new QoreStringNode(tls_cipher_version) : nullptr;
        }
        return tls_cipher_name_set ? new QoreStringNode(tls_cipher_name) : nullptr;
    }

    DLLLOCAL int setSslVerifyMode(int mode, ExceptionSink* xsink = nullptr) {
        //printd(5, "qore_socket_private::setSslVerifyMode() this: %p mode: %d\n", this, mode);
        const char* mname;
        if (mode == QORE_SSL_VERIFY_MODE_UNSET) {
            // the client connections of the socket follow the process-wide mode again
            ssl_verify_mode = SSL_VERIFY_NONE;
            ssl_verify_mode_set = false;
            mname = "resetSslVerifyMode";
        } else {
            ssl_verify_mode = mode;
            ssl_verify_mode_set = true;
            mname = "setSslVerifyMode";
        }
        tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
        // an established session applies the settings as a connection set up now would (qore#8721)
        if (SslRef s = getSsl()) {
            return s->reapplyVerifyMode(xsink, mname);
        }
        return 0;
    }

    //! Returns the verification mode set on the socket, or QORE_SSL_VERIFY_MODE_UNSET if none is set
    DLLLOCAL int getSslVerifyModeSetting() const {
        return ssl_verify_mode_set ? ssl_verify_mode : QORE_SSL_VERIFY_MODE_UNSET;
    }

    //! Returns true if a certificate is pinned for the TLS client connections of the socket (qore#8723)
    /** A TLS client connection of a socket with a pinned certificate is accepted only if the certificate of the peer
        is identical (in DER format) to the pinned certificate, whatever the verification mode
    */
    DLLLOCAL bool hasSslPinnedCert() const {
        return !ssl_pinned_cert_der.empty();
    }

    //! Sets or clears (with an empty string) the certificate pinned for the TLS client connections (qore#8723)
    /** @param der the DER bytes of the certificate; an empty string clears the pin

        Applies to the client connections set up afterwards
    */
    DLLLOCAL void setSslPinnedCert(std::string der) {
        ssl_pinned_cert_der = std::move(der);
        tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
    }

    //! Copies the verification settings of another socket, keeping a mode that is not set unset
    /** Used for the sockets accepted by a listening socket; the pinned certificate, which applies only to client
        connections, is not copied
    */
    DLLLOCAL void copySslVerifySettings(const qore_socket_private& src) {
        setSslVerifyMode(src.getSslVerifyModeSetting());
        acceptAllCertificates(src.ssl_accept_all_certs);
        ssl_verify_host = src.ssl_verify_host;
    }

    //! Sets the TLS verification settings of a client socket that is not yet in use (qore#8721)
    /** @param mode the verification mode, or QORE_SSL_VERIFY_MODE_UNSET to follow the process-wide mode
        @param verify_host the host name that the certificate of the peer is verified for, or nullptr for the target
        host of the connection
    */
    DLLLOCAL void setClientSslVerify(int mode, const char* verify_host) {
        setSslVerifyMode(mode);
        ssl_verify_host = verify_host ? verify_host : "";
    }

    //! Returns the host name that the certificate of the peer of a client connection is verified for
    DLLLOCAL const std::string& getClientVerifyHost() const {
        return ssl_verify_host.empty() ? client_target : ssl_verify_host;
    }

    //! Returns the verification mode of a client connection set up now (qore#8721)
    /** A mode set explicitly on the socket (setSslVerifyMode(), also \c SSL_VERIFY_NONE) takes precedence; a socket
        that accepts all certificates (acceptAllCertificates()) does not fail on any certificate whatever the mode;
        otherwise the process-wide mode decides: \c SSL_VERIFY_PEER with TlsVerifyMode::Strict, \c SSL_VERIFY_NONE
        with TlsVerifyMode::Tolerant

        A certificate pinned on the socket (ssl_pinned_cert_der) takes precedence over all of these: the mode is then
        \c SSL_VERIFY_PEER, and the connection checks the pin instead of the certificate chain and the host name
        (qore#8723)

        @param from_global set to true if the mode is \c SSL_VERIFY_PEER because of the process-wide mode
        @param use_pin false for a connection that the pin does not apply to (the connection to an HTTPS proxy)
    */
    DLLLOCAL int getClientSslVerifyMode(bool& from_global, bool use_pin = true) const {
        from_global = false;
        // a pinned certificate is checked by its own verification, which needs no host name (qore#8723)
        if (use_pin && hasSslPinnedCert()) {
            return SSL_VERIFY_PEER;
        }
        if (ssl_verify_mode_set) {
            return ssl_verify_mode;
        }
        if (qore_global_tls_verify_mode.load(std::memory_order_relaxed) == QORE_TLS_VERIFY_STRICT) {
            from_global = !ssl_accept_all_certs;
            return SSL_VERIFY_PEER;
        }
        return SSL_VERIFY_NONE;
    }

    DLLLOCAL int acceptAllCertificates(bool accept_all = true, ExceptionSink* xsink = nullptr) {
        ssl_accept_all_certs = accept_all;
        tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
        // an established session applies the settings as a connection set up now would (qore#8721)
        if (SslRef s = getSsl()) {
            return s->reapplyVerifyMode(xsink, "acceptAllCertificates");
        }
        return 0;
    }

    DLLLOCAL void setSslErrorString(QoreStringNode* err_str) {
        if (ssl_err_str) {
            ssl_err_str->concat("; ");
            qore_string_private::get(ssl_err_str)->concat(err_str);
            err_str->deref();
        } else {
            ssl_err_str = err_str;
        }
    }

    DLLLOCAL static void getUsageInfo(const QoreSocket& sock, QoreHashNode& h, const QoreSocket& s) {
        sock.priv->getUsageInfo(h, *s.priv);
    }

    //! Appends the state of the TLS connection and of the system's socket to \a str (qore#7826)
    /** For the error of a request that timed out: what the TLS connection has not sent and has to retry (see
        SSLSocketHelper::describeIoState()), the sizes of the socket's buffers and the bytes in them and, on Linux,
        the peer's window and when data was last sent and received.  Numbers only: no data, address or credential.
        The values are read from the system when this is called.  Can be called from any thread that keeps the
        socket alive.
    */
    DLLLOCAL void describeTransport(QoreString& str);

    //! Returns the bytes in the send buffer of \a fd that the peer has not acknowledged, or 0 if unknown
    DLLLOCAL static int64 getUnacknowledgedBytes(int fd);

    DLLLOCAL static qore_socket_private* get(QoreSocket& sock) {
        return sock.priv;
    }

    DLLLOCAL static const qore_socket_private* get(const QoreSocket& sock) {
        return sock.priv;
    }

    DLLLOCAL static void captureRemoteCert(X509_STORE_CTX* x509_ctx);

    //! Captures the given certificate of the peer if the current socket captures remote certificates
    /** For the certificate verification callback of a connection with a pinned certificate, whose store context has
        no current certificate (qore#8723)
    */
    DLLLOCAL static void captureRemoteCert(X509* x509);

    DLLLOCAL static QoreListNode* poll(const QoreListNode* poll_list, int timeout_ms, ExceptionSink* xsink);

    //! returns the Qore values held by the socket (event queue/arg, warning queue/arg, and the values in the queues of
    //! its QUIC sessions) for the sandbox trusted-value check, or nullptr if a lock is contended, allocation fails, or
    //! a stream that an HTTP/2 or QUIC session sends can hold values that are not known (qore#9742)
    DLLLOCAL QoreListNode* getValuesForCheck() const;

    //! adds the values in the queues of the socket's QUIC sessions to \a values (qore#9742)
    /** @return 0 if all values were given, -1 if they cannot be read; see getValuesForCheck()

        @throw std::bad_alloc is handled by the caller
    */
    DLLLOCAL int getQuicValuesForCheck(QoreListNode& values) const;
};

DLLLOCAL QoreListNode* qore_socket_check_values(AbstractPrivateData* pd);

#ifdef DEBUG
//! Debug builds: returns a new object for a controller wrapper of the socket, which has an I/O identity of its own
/** For the C++ unit tests; the wrappers that the controller-backed socket methods make are of the same class
*/
DLLLOCAL QoreObject* qore_socket_dbg_new_controller_pollable(QoreSocket* s);

//! Debug builds: if true, a TCP connect attempt is not checked right after connect() returns EINPROGRESS
/** For the C++ unit tests of the attempts whose result is read when the descriptor is writable, after it has been
    registered (see SocketConnectInetHappyEyeballsPollState::continuePoll())
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_connect_no_immediate_check;
//! Debug-only: if true, an IPv6 socket bound by bindINET() gets IPV6_V6ONLY=1 before the bind (qore#7951)
DLLLOCAL extern std::atomic<bool> qore_dbg_socket_force_v6only;

//! Debug builds: if true, a TCP connect attempt that connect() left in progress is checked only once it is writable
/** For the C++ unit tests of the attempts whose result the check right after connect() finds, which on macOS a
    loopback connection has only after connect() has returned (see SocketConnectInetHappyEyeballsPollState::continuePoll())
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_connect_complete_before_immediate_check;

//! Debug builds: if set, called by a happy-eyeballs connect step right before it checks its attempts
/** For the C++ unit tests of a close of the socket by another thread while the step runs (it holds the lock of the
    connect operation, not the socket's @ref qore_socket_private::close_m): see
    SocketConnectInetHappyEyeballsPollState::continuePoll()
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_before_check_attempts;
//! Debug builds: if set, called by a happy-eyeballs connect step right after it checked that the socket was not
//! closed, before it checks its attempts
/** For the C++ unit tests of a close by another thread that lands after the step's check of the socket
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_after_socket_check;

//! Debug builds: if set, called by a happy-eyeballs connect step right before the socket takes the winning attempt's
//! descriptor over
/** For the C++ unit tests of a close of the socket by another thread after the step has checked that the socket was not
    closed (see SocketConnectInetHappyEyeballsPollState::assignWinner())
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_before_assign_winner;

//! Debug builds: if set, called by a happy-eyeballs connection right before it gives the socket a descriptor
/** With the place: 1 the winner when the socket has none, 2 the winner replacing the socket's descriptor, 3 another
    attempt replacing the descriptor of a failed attempt, 4 the first attempt in progress; for the C++ unit tests of a
    close of the socket between the connection's check and the adoption, which the adoption refuses with the socket's
    close lock held (qore#7003)
*/
DLLLOCAL extern std::atomic<void (*)(int)> qore_dbg_connect_before_adopt;

//! Debug builds: if set, called by a happy-eyeballs connection step while it resolves the host
/** For the C++ unit tests of a close of the socket while the connection has no descriptor yet (qore#7003)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_in_resolve;

//! Debug builds: if true, the next check of the attempt that the socket took over fails (ECONNREFUSED) once another
//! attempt is in progress; reset when it is used
/** For the C++ unit tests of the replacement of a failed attempt's descriptor by another attempt's (qore#7003)
*/
DLLLOCAL extern std::atomic<bool> qore_dbg_connect_fail_held_attempt;

//! Debug builds: if not 0, the next connect() of a Happy Eyeballs attempt is not made and fails with this error; reset
//! when it is used
/** For the C++ unit tests of a connect() that fails with an error that no system returns for a TCP connection, such as
    EAGAIN (qore#9342)
*/
DLLLOCAL extern std::atomic<int> qore_dbg_he_connect_errno;

//! Debug builds: if set, called by a UNIX socket connection right before it gives the socket its descriptor
/** For the C++ unit tests of a close of the socket by another thread at that point (qore#7156)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_unix_connect_before_adopt;

//! Debug builds: the designated UNIX connect reports pending once on this thread (qore#7156)
DLLLOCAL extern thread_local constinit const AbstractPollState* qore_dbg_unix_connect_pending;

//! Debug builds: if set, called by the check of a UNIX socket connection with the descriptor that it uses
/** For the C++ unit tests of a close of the socket by another thread while the check uses it (qore#7156)
*/
DLLLOCAL extern std::atomic<void (*)(int)> qore_dbg_unix_connect_before_check;

//! Debug builds: if set, called by a UNIX socket connection after its check and before the connection's state is set
/** For the C++ unit tests of a close of the socket by another thread at that point (qore#7156)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_unix_connect_before_connected;

//! Debug builds: if set, called by a UNIX socket connection after its state was set
/** For the C++ unit tests of a close of the socket by another thread at that point (qore#7156)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_unix_connect_after_connected;

//! Debug builds: if set, called by a happy-eyeballs connection after the socket took the winner's descriptor and
//! before the connection's state is set
/** For the C++ unit tests of a close of the socket by another thread at that point (qore#7003)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_before_connected;

//! Debug builds: if set, called by a happy-eyeballs connection after its state was set
/** For the C++ unit tests of a close of the socket by another thread at that point (qore#7003)
*/
DLLLOCAL extern std::atomic<void (*)()> qore_dbg_connect_after_connected;

//! Debug builds: the counts of the attempts of happy-eyeballs connects, by address family (index 0: IPv4, 1: IPv6)
/** For the tests that make a connect race two address families (qore#7054): they show that the race ran, with the
    attempt of one family started while the attempt of the other was still in progress and given up in progress when
    the other one won.  Process-wide; read and reset with the dbg_happy_eyeballs_counters*() functions.
*/
struct QoreDbgHappyEyeballsCounters {
    //! the attempts started (connect() called)
    std::atomic<int64_t> started[2] = {};
    //! the attempts started while another attempt of the same connect was in progress
    std::atomic<int64_t> started_while_racing[2] = {};
    //! the attempts that were still in progress when another attempt won
    std::atomic<int64_t> lost_in_progress[2] = {};
    //! the attempts that were still in progress when the connect ended without a winner (closed, canceled, failed)
    std::atomic<int64_t> ended_in_progress[2] = {};
};
DLLLOCAL extern QoreDbgHappyEyeballsCounters qore_dbg_he_counters;

#ifndef _Q_WINDOWS
//! Debug builds: if not 0, the connect checked behaves as if the confirming zero-byte send failed with EPIPE
/** For the C++ unit tests of the error that a failed connect reports (issue #6119) and of a made connection whose
    peer closed it before the confirming send (issue #9999): makes the interleaving deterministic on every platform.
    The check of a nonblocking connect reads the pending error (SO_ERROR), then confirms the connection with a
    zero-byte send; when the connect fails between the two, Darwin fails the send with EPIPE, as the failure marks the
    socket unable to send, while the connect's error is still pending.  When > 0, every check of a connect whose
    pending error is read as 0 behaves so: the send fails with EPIPE and does not reach the system, and the next read
    of the pending error returns this error, once.  When < 0, the send fails with EPIPE and the next read of the
    pending error returns 0 (the connection succeeded and the peer closed it before the probe).  It is process-wide,
    as a connect is checked in an I/O thread: the C++ unit tests run one after the other, so no other connect sees it.
*/
DLLLOCAL extern std::atomic<int> qore_dbg_connect_error_after_so_error_read;

//! Debug builds: if not 0, the first check that qore_dbg_connect_error_after_so_error_read applies to fails with this
//! error instead, and this is reset to 0
/** For the C++ unit tests of connects whose attempts fail with different errors (Happy Eyeballs)
*/
DLLLOCAL extern std::atomic<int> qore_dbg_connect_first_error_after_so_error_read;

//! Debug builds: if not 0, errno is set to this after a failed connect attempt's descriptor is given up or a socket's
//! descriptor is closed
/** For the C++ unit tests of the error that a failed connect reports: models a system call made while the failed
    attempt is given up or the socket is closed that changes errno, so that an error read from errno after it is not
    the connect's
*/
DLLLOCAL extern std::atomic<int> qore_dbg_errno_after_connect_close;
#endif
#endif

#endif
