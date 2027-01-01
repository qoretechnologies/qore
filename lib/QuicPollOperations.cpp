/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QuicPollOperations.cpp

    Qore Programming Language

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include <qore/QoreAbstractLoggerInterface.h>

#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/QorePollCompat.h"
#include "qore/intern/QoreThreadScratch.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <set>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

// Maximum packets per recvmmsg() batch
constexpr int QUIC_MAX_RECV_BATCH = 16;
// QUIC_RECV_BUF_SIZE is defined in QC_SocketPollOperation.h

// Shared sendmmsg() batch helper for QUIC I/O
#include "qore/intern/QuicCommon.h"

// The poll timeout of an operation for the next timer of its connection (qore_quic_poll_timeout_ms()); with no timer
// pending (ngtcp2_conn_get_expiry2() == UINT64_MAX), QORE_QUIC_NO_TIMER_POLL_MS.  Per RFC 9002, ACK-only packets are
// not loss-detected, so the peer's retransmission timer drives recovery then.
#include "qore/intern/QuicPollTimeout.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreNetInternal.h"

//! Maximum packets to process per continuePoll() call for QUIC client connections.
/** Prevents a single connection from monopolizing the shared I/O thread when
    multiple QUIC connections are active.  At ~1μs/packet, a budget of 32 gives
    ~32μs per continuePoll() call, ensuring fair scheduling across connections.
    When the budget is exhausted and more packets remain, continuePoll() returns
    poll_info with poll_timeout_ms=0 to trigger an immediate re-poll.
*/
static constexpr int QUIC_CLIENT_RECV_BUDGET = 32;

//! Grace period (nanoseconds) after the first ICMP "port unreachable" during
//! a QUIC client handshake before failing the operation with
//! QUIC-CONNECT-REFUSED.  Linux rate-limits destination-unreachable ICMPs
//! (~1 per second per peer), so a "consecutive count" approach can't tell a
//! permanently closed UDP port from a transient bind race — only the first
//! refusal reliably surfaces.  This grace window lets ngtcp2's PTO retransmits
//! succeed if the peer's UDP listener was just briefly missing (e.g., a server
//! restart that races with our Initial), while still failing fast on a closed
//! port instead of burning the entire connect_timeout.  1.5 s comfortably
//! covers a couple of PTO retransmits at the typical 333 ms initial RTT.
static constexpr int64_t QUIC_ECONNREFUSED_GRACE_NS = 1500000000LL;

//! Returns the grace period (nanoseconds) after the first ICMP "port unreachable" of a QUIC client handshake
/** QUIC_ECONNREFUSED_GRACE_NS, except in a DEBUG build, where the test hook QORE_QUIC_TEST_ECONNREFUSED_GRACE_MS
    (milliseconds, 0 or more) replaces it, so a test of a refused connection does not wait for the grace period of
    each attempt: with 0 the handshake fails at its next poll, which the operation asks for at once (see
    clampPollTimeoutToDeadline()).  Read for every refusal because tests scope the variable to one case in a shared
    test process; a value that is not a number of milliseconds is ignored.
*/
static int64_t quic_econnrefused_grace_ns() {
#ifdef DEBUG
    QoreEnvironmentValue ms_holder("QORE_QUIC_TEST_ECONNREFUSED_GRACE_MS");
    if (const char* ms = ms_holder.c_str()) {
        char* end;
        errno = 0;
        long long v = strtoll(ms, &end, 10);
        if (*ms && !*end && !errno && v >= 0 && v <= 3600000LL) {
            return static_cast<int64_t>(v) * 1000000LL;
        }
    }
#endif
    return QUIC_ECONNREFUSED_GRACE_NS;
}

#ifdef DEBUG
//! Test hook: QORE_QUIC_TEST_INJECT_ECONNREFUSED refuses the first read of a QUIC client handshake (DEBUG builds)
/** When the variable is set (to any value), the first read of the handshake of each QUIC client connection attempt,
    and of the handshake of an operation that connects a single address, reports an ICMP refusal (ECONNREFUSED)
    instead of reading the socket, which arms the grace period of the refusal (see quic_econnrefused_grace_ns()) as a
    refusal of the peer's port would; the datagrams of the peer stay queued on the socket for the next read.  With
    QORE_QUIC_TEST_ECONNREFUSED_GRACE_MS=0 a test then makes the next pass of a handshake whose peer has answered start
    after the end of the grace period, without depending on the timing of ICMP messages.  Read for every read until
    it has refused one, because tests scope the variable to one case in a shared test process.

    @param injected the flag of the handshake; set when the read is refused

    @return true if the read is refused
*/
static bool quic_test_inject_refusal(bool& injected) {
    if (injected) {
        return false;
    }
    QoreEnvironmentValue holder("QORE_QUIC_TEST_INJECT_ECONNREFUSED");
    if (!holder.c_str()) {
        return false;
    }
    injected = true;
    return true;
}
#endif

static int quic_input_stream_pollable_descriptor(InputStream* is, const char* err, ExceptionSink* xsink) {
    if (!is->supportsNonBlockingIo()) {
        return -1;
    }

    int fd = is->getPollableDescriptor();
    if (fd < 0) {
        xsink->raiseException(err, "InputStream reports non-blocking I/O support but returned no pollable descriptor");
    }
    return fd;
}

//! Set the "poll_timeout_ms" key on a poll info hash based on the next QUIC timer expiry.
/** Translates the ngtcp2 timer expiry into a poll timeout hint so the I/O thread's poll() wakes when the
    connection's earliest timer is due (qore_quic_poll_timeout_ms()).  Every timer is honoured, however close or
    late: the earliest one is often ngtcp2's pacing timer, due some microseconds after a packet was sent, and the
    delayed acknowledgement, probe timeout and keep-alive timers come after it, so replacing a near or due timer with
    the 1 s fallback postponed all of them (a late acknowledgement put the next keep-alive PING at the idle
    deadline).
    @param poll_info the poll info hash to update (must not be nullptr)
    @param expiry the next timer expiry (UINT64_MAX if no timer pending)
    @param xsink for exception handling
*/
static void setPollTimeoutFromExpiry(QoreHashNode* poll_info, ngtcp2_tstamp expiry, ExceptionSink* xsink) {
    poll_info->setKeyValue("poll_timeout_ms", qore_quic_poll_timeout_ms(expiry, QuicSession::timestamp()), xsink);
}

//! Clamp poll_timeout_ms so the I/O thread wakes no later than deadline_ns.
/** Used when a handshake deadline is active: ngtcp2's retransmission timer may
    point further out than our connect_timeout, so we shorten the poll window to
    ensure continuePoll() re-runs in time to fail the op with QUIC-HANDSHAKE-TIMEOUT.
    @param poll_info the poll info hash (must not be nullptr)
    @param deadline_ns absolute deadline (ngtcp2 timestamp, ns); <=0 disables
    @param xsink for exception handling
*/
static void clampPollTimeoutToDeadline(QoreHashNode* poll_info, int64_t deadline_ns,
                                       ExceptionSink* xsink) {
    if (deadline_ns <= 0 || !poll_info) {
        return;
    }
    ngtcp2_tstamp now = QuicSession::timestamp();
    int64_t remaining_ms;
    if (static_cast<int64_t>(now) >= deadline_ns) {
        remaining_ms = 0;  // deadline passed; fire immediately on next poll
    } else {
        int64_t remaining_ns = deadline_ns - static_cast<int64_t>(now);
        remaining_ms = remaining_ns / 1000000;
        if (remaining_ns % 1000000) {
            ++remaining_ms;  // round up so we don't wake one tick early
        }
    }
    QoreValue ptv = poll_info->getKeyValue("poll_timeout_ms");
    if (ptv.getType() == NT_INT) {
        int64_t current_ms = ptv.getAsBigInt();
        // -1 = wait indefinitely; anything negative shouldn't happen here but
        // treat as "no bound" so we still clamp it down
        if (current_ms < 0 || remaining_ms < current_ms) {
            poll_info->setKeyValue("poll_timeout_ms", remaining_ms, xsink);
        }
    } else {
        poll_info->setKeyValue("poll_timeout_ms", remaining_ms, xsink);
    }
}

//! Log and clear a packet-read exception from recvAndDispatchQuicPackets(), and emit a terminal
//! CONNECTION_CLOSE frame when required by the ngtcp2 contract (qore#8355).
/** Sessions marked dropped_ (server NGTCP2_ERR_RETRY / NGTCP2_ERR_DROP_CONN) are dropped silently without
    CONNECTION_CLOSE or warning log noise; all other terminal read errors attempt writeConnectionClose() (using
    the locally recorded ccerr and the session's local address for multi-homed hosts) so the peer receives the
    error code and ngtcp2 transitions into the closing period.
*/
static void handleDispatchReadError(int fd, QuicSession* target, ExceptionSink* xsink, int batch_count) {
    if (target->isDropped()) {
        xsink->clear();
        return;
    }

    std::string err_text;
    std::string desc_text;
    {
        QoreStringValueHelper err_str(xsink->getExceptionErr());
        QoreStringValueHelper desc_str(xsink->getExceptionDesc());
        err_text = *err_str ? err_str->c_str() : "unknown";
        desc_text = *desc_str ? desc_str->c_str() : "unknown";
    }
    xsink->clear();

    // writeConnectionClose() itself returns 0 if conn_ is null or already in closing/draining period,
    // so attempting it here also covers fatal errors (ngtcp2_err_is_fatal) per ngtcp2.h:4283.
    uint8_t close_buf[1280];
    ssize_t close_len = target->writeConnectionClose(close_buf, sizeof(close_buf));
    if (close_len > 0) {
        struct sockaddr_storage remote_addr;
        socklen_t remote_addrlen = 0;
        target->getRemoteAddrCopy(remote_addr, remote_addrlen);
        struct sockaddr_storage local_addr;
        socklen_t local_addrlen = 0;
        target->getLocalAddrCopy(local_addr, local_addrlen);
        try {
            QuicPacketBatch close_batch;
            close_batch.addPacket(close_buf, static_cast<size_t>(close_len));
            (void)sendQuicPacketsBatch(fd, close_batch,
                reinterpret_cast<const struct sockaddr*>(&remote_addr), remote_addrlen,
                local_addrlen ? reinterpret_cast<const struct sockaddr*>(&local_addr) : nullptr, local_addrlen);
        } catch (const std::bad_alloc&) {
            // best-effort close notification
        }
    }

    std::string batch_info = batch_count > 0 ? (", " + std::to_string(batch_count) + " packets") : std::string();
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: %s error (session %lld%s%s): %s: %s",
        batch_count > 0 ? "readPacketBatch" : "readPacket",
        (long long)target->getSessionId(),
        target->isClosed() ? ", now closed" : "",
        batch_info.c_str(),
        err_text.c_str(),
        desc_text.c_str());
}

#ifdef DEBUG
void qore_quic_test_handle_dispatch_read_error(int fd, QuicSession* target, ExceptionSink* xsink, int batch_count) {
    handleDispatchReadError(fd, target, xsink, batch_count);
}
#endif

//! Answers a datagram that no connection of the listener takes with a stateless reset, if it is to be answered
/** RFC 9000 section 10.3 (qore#6931): a short-header packet of a connection that the listener does not know (it
    restarted, or the connection was removed) is answered with a stateless reset, which ends the client's connection
    at once instead of when its timers expire; QoreDatagramDispatcher::makeStatelessReset() decides whether, and makes
    the reset smaller than the packet and rate-limited.  A failure to send it is ignored, as for a lost datagram.
*/
static void quic_send_stateless_reset(int fd, QoreDatagramDispatcher& dispatcher, const uint8_t* pkt, size_t pktlen,
        const struct sockaddr* peer, socklen_t peerlen, const struct sockaddr* local, socklen_t locallen) {
    if (!dispatcher.hasStatelessResetKey()) {
        return;
    }
    uint8_t reset[QoreDatagramDispatcher::StatelessResetMaxRandLen + NGTCP2_STATELESS_RESET_TOKENLEN];
    size_t len = dispatcher.makeStatelessReset(pkt, pktlen, reset, sizeof(reset), QuicSession::timestamp());
    if (!len) {
        return;
    }
    try {
        QuicPacketBatch batch;
        batch.addPacket(reset, len);
        if (sendQuicPacketsBatch(fd, batch, peer, peerlen, local, locallen) > 0) {
#ifdef DEBUG
            // counted for dbg_quic_stateless_reset_counts(), which only a debug build has
            qore_dbg_quic_stateless_resets_sent.fetch_add(1, std::memory_order_relaxed);
#endif
        }
    } catch (const std::bad_alloc&) {
        // the reset is not sent, as a lost one
    }
}

//! Ends the dispatch of packets to a session: handles the error of the read, and a connection that has closed
/** Logs the details of an error, emits CONNECTION_CLOSE if required, and continues: a single session error should not
    stop the server from receiving packets for other sessions.

    The operations that send a response read the packets of all the sessions of the listener, whose own operation does
    not run meanwhile, or sees the close only with the next timer of a connection: the threads that read from a session
    whose connection closed are told here (issue #9817).
*/
static void endDispatch(int fd, QuicSession* target, ExceptionSink* xsink, int batch_count) {
    if (*xsink) {
        handleDispatchReadError(fd, target, xsink, batch_count);
    }
    if (target->isServer() && target->isClosed()) {
        target->endReads();
    }
}

//! Batch-receive and dispatch QUIC packets via recvmmsg (Linux) or recvmsg (other).
/** Receives all available packets from the socket and dispatches them to their
    target QuicSession via CID-based routing.  On Linux, uses recvmmsg + readPacketBatch
    for batched processing with a single lock acquisition per session.
    @param fd the UDP socket file descriptor
    @param dispatcher CID-based packet router
    @param local_addr cached local address (from getsockname)
    @param local_addrlen local address length
    @param recv_buf fallback receive buffer (used on non-Linux platforms)
    @param recv_buf_size size of recv_buf
    @param spriv the socket private data used to pin dispatched sessions: the
           dispatcher returns session IDs, and each hit must be resolved to a
           shared_ptr via spriv->getQuicSession() — a miss means the session was
           removed (reaped/aborted) and the packet is dropped, so a session
           whose destruction is pending on another thread can never be accessed
    @param xsink exception sink
    @return 0 on success, -1 on fatal error
*/
static int recvAndDispatchQuicPackets(int fd, QoreDatagramDispatcher& dispatcher,
    const struct sockaddr_storage& local_addr, socklen_t local_addrlen,
    uint8_t* recv_buf, size_t recv_buf_size, qore_socket_private* spriv,
    ExceptionSink* xsink) {
#ifdef __linux__
    // Batch receive with recvmmsg for reduced syscall overhead.
    // All large arrays are per-thread heap scratch to avoid ~41KB of stack pressure per call
    // (receive buffers + mmsghdr + iovec + sockaddr_storage + cmsg + batch + pkt_locals); they are not
    // static thread_local objects, which would take their size from the stack of every thread (see
    // QoreThreadScratch)
    struct RecvBatchScratch {
        uint8_t bufs[QUIC_MAX_RECV_BATCH][QUIC_RECV_BUF_SIZE];
        struct mmsghdr msgs[QUIC_MAX_RECV_BATCH];
        struct iovec iovecs[QUIC_MAX_RECV_BATCH];
        struct sockaddr_storage addrs[QUIC_MAX_RECV_BATCH];
        alignas(alignof(struct cmsghdr)) uint8_t cmsg_bufs[QUIC_MAX_RECV_BATCH][QUIC_CMSG_BUF_SIZE];
        QuicReceivedPacket batch[QUIC_MAX_RECV_BATCH];
        struct sockaddr_storage pkt_locals[QUIC_MAX_RECV_BATCH];
    };
    QoreThreadScratch<RecvBatchScratch> scratch;
    if (!scratch) {
        xsink->raiseErrnoException("QUIC-RECV-ERROR", ENOMEM, "cannot allocate the receive buffers of this thread");
        return -1;
    }
    auto& bufs = scratch->bufs;
    auto& msgs = scratch->msgs;
    auto& iovecs = scratch->iovecs;
    auto& addrs = scratch->addrs;
    auto& cmsg_bufs = scratch->cmsg_bufs;
    auto& batch = scratch->batch;
    auto& pkt_locals = scratch->pkt_locals;
    while (true) {
        memset(msgs, 0, sizeof(msgs));

        for (int i = 0; i < QUIC_MAX_RECV_BATCH; ++i) {
            iovecs[i].iov_base = bufs[i];
            iovecs[i].iov_len = QUIC_RECV_BUF_SIZE;
            msgs[i].msg_hdr.msg_name = &addrs[i];
            msgs[i].msg_hdr.msg_namelen = sizeof(addrs[i]);
            msgs[i].msg_hdr.msg_iov = &iovecs[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
            msgs[i].msg_hdr.msg_control = cmsg_bufs[i];
            msgs[i].msg_hdr.msg_controllen = QUIC_CMSG_BUF_SIZE;
        }

#ifdef DEBUG
        qore_quic_test_note_receive_fd(fd);
#endif
        int nrecv = recvmmsg(fd, msgs, QUIC_MAX_RECV_BATCH, MSG_DONTWAIT, nullptr);
        if (nrecv < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return 0;  // no more data available
            }
            if (errno == EINTR) {
                continue;  // retry on signal interruption
            }
            xsink->raiseErrnoException("QUIC-RECV-ERROR", errno, "recvmmsg() failed");
            return -1;
        }
        if (nrecv == 0) {
            return 0;
        }
#ifdef DEBUG
        for (int i = 0; i < nrecv; ++i) {
            qore_quic_test_note_received(fd, reinterpret_cast<const struct sockaddr*>(&addrs[i]), 1);
        }
#endif

        // Batch packets by target session for readPacketBatch();
        // common case: all packets go to the same session (single client).
        // Invariant: batch_count <= nrecv <= QUIC_MAX_RECV_BATCH (packets are
        // only accumulated, never added beyond what recvmmsg returned).
        int batch_count = 0;
        QuicSession* batch_target = nullptr;
        // Pins batch_target for the lifetime of the accumulated batch
        std::shared_ptr<QuicSession> batch_target_sp;

        for (int i = 0; i < nrecv; ++i) {
            // Discard truncated datagrams — ngtcp2 would reject partial packets
            if (msgs[i].msg_hdr.msg_flags & MSG_TRUNC) {
                continue;
            }
            size_t pkt_len = msgs[i].msg_len;
            if (pkt_len == 0) {
                continue;
            }

            // Route to the correct session via dispatcher; drop packets
            // with unrecognized DCIDs rather than misrouting them.  Pin the
            // session through the owning map — a miss means the session was
            // removed and the packet must be dropped (see function docs)
            int64_t sid = dispatcher.dispatch(bufs[i], pkt_len);
            std::shared_ptr<QuicSession> target_sp;
            if (sid >= 0) {
                target_sp = spriv ? spriv->getQuicSession(sid) : nullptr;
            }
            if (!target_sp) {
                // a packet of a connection that the listener does not know is answered with a stateless reset
                // (qore#6931)
                struct sockaddr_storage reset_local;
                memcpy(&reset_local, &local_addr, local_addrlen);
                extractPktinfoAddr(cmsg_bufs[i], msgs[i].msg_hdr.msg_controllen, local_addr.ss_family, &reset_local);
                quic_send_stateless_reset(fd, dispatcher, bufs[i], pkt_len,
                    reinterpret_cast<const struct sockaddr*>(&addrs[i]), msgs[i].msg_hdr.msg_namelen,
                    reinterpret_cast<const struct sockaddr*>(&reset_local), local_addrlen);
                continue;
            }
            QuicSession* target = target_sp.get();

            // Per-packet local address from pktinfo
            assert(batch_count < QUIC_MAX_RECV_BATCH);
            memcpy(&pkt_locals[batch_count], &local_addr, local_addrlen);
            extractPktinfoAddr(cmsg_bufs[i], msgs[i].msg_hdr.msg_controllen,
                               local_addr.ss_family, &pkt_locals[batch_count]);

            if (target == batch_target || !batch_target) {
                // Same session (or first packet) — accumulate in batch
                batch_target = target;
                batch_target_sp = target_sp;
                ngtcp2_path& path = batch[batch_count].path;
                path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&pkt_locals[batch_count]);
                path.local.addrlen = local_addrlen;
                path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&addrs[i]);
                path.remote.addrlen = msgs[i].msg_hdr.msg_namelen;
                batch[batch_count].data = bufs[i];
                batch[batch_count].len = pkt_len;
                ++batch_count;
            } else {
                // Different session — flush current batch first
                if (batch_count > 0) {
                    batch_target->readPacketBatch(batch, batch_count, xsink);
                    endDispatch(fd, batch_target, xsink, batch_count);
                }
                // Start new batch for the different session.
                // saved_idx captures where the current packet's pktinfo was
                // written (at pkt_locals[batch_count] above, before the
                // if/else).  After resetting batch_count to 0, we relocate
                // that entry to pkt_locals[0] so it becomes the first element
                // of the new batch.  When saved_idx == 0, source and dest
                // are already the same slot, so no copy is needed.
                int saved_idx = batch_count;
                batch_target = target;
                batch_target_sp = target_sp;
                batch_count = 0;
                if (saved_idx != 0) {
                    memcpy(&pkt_locals[0], &pkt_locals[saved_idx], sizeof(pkt_locals[0]));
                }
                ngtcp2_path& path = batch[0].path;
                path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&pkt_locals[0]);
                path.local.addrlen = local_addrlen;
                path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&addrs[i]);
                path.remote.addrlen = msgs[i].msg_hdr.msg_namelen;
                batch[0].data = bufs[i];
                batch[0].len = pkt_len;
                ++batch_count;
            }
        }

        // Flush remaining batch
        if (batch_target && batch_count > 0) {
            batch_target->readPacketBatch(batch, batch_count, xsink);
            endDispatch(fd, batch_target, xsink, batch_count);
        }

        // If we received fewer than the batch size, the buffer is drained
        if (nrecv < QUIC_MAX_RECV_BATCH) {
            break;
        }
    }
    return 0;
#else
    // Drain all available incoming packets one at a time
    // Per-thread heap scratch to reduce stack pressure (see QuicCommon.h for rationale); not static
    // thread_local objects, which would take their size from the stack of every thread (see QoreThreadScratch)
    struct RecvScratch {
        struct sockaddr_storage src_addr;
        alignas(alignof(struct cmsghdr)) uint8_t cmsg_buf[QUIC_CMSG_BUF_SIZE];
    };
    QoreThreadScratch<RecvScratch> scratch;
    if (!scratch) {
        xsink->raiseErrnoException("QUIC-RECV-ERROR", ENOMEM, "cannot allocate the receive buffers of this thread");
        return -1;
    }
    auto& src_addr = scratch->src_addr;
    auto& cmsg_buf = scratch->cmsg_buf;
    while (true) {
        socklen_t src_addrlen = sizeof(src_addr);
        size_t cmsg_len = sizeof(cmsg_buf);
#ifdef DEBUG
        qore_quic_test_note_receive_fd(fd);
#endif
        ssize_t nread = recvQuicPacket(fd, recv_buf, recv_buf_size, MSG_DONTWAIT,
                                        reinterpret_cast<struct sockaddr*>(&src_addr), &src_addrlen,
                                        cmsg_buf, &cmsg_len);
        if (nread < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return 0;  // no more data available
            }
            if (errno == EMSGSIZE) {
                continue;  // truncated datagram discarded; continue draining
            }
            xsink->raiseErrnoException("QUIC-RECV-ERROR", errno, "recvmsg() failed");
            return -1;
        }
        if (nread == 0) {
            return 0;
        }

        // Route to the correct session via dispatcher; drop packets
        // with unrecognized DCIDs rather than misrouting them.  Pin the session
        // through the owning map — a miss means the session was removed and the
        // packet must be dropped (see function docs)
        int64_t sid = dispatcher.dispatch(recv_buf, static_cast<size_t>(nread));
        std::shared_ptr<QuicSession> target_sp;
        if (sid >= 0 && spriv) {
            target_sp = spriv->getQuicSession(sid);
        }
        if (!target_sp) {
            // a packet of a connection that the listener does not know is answered with a stateless reset
            // (qore#6931)
            struct sockaddr_storage reset_local;
            memcpy(&reset_local, &local_addr, local_addrlen);
            extractPktinfoAddr(cmsg_buf, cmsg_len, local_addr.ss_family, &reset_local);
            quic_send_stateless_reset(fd, dispatcher, recv_buf, static_cast<size_t>(nread),
                reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen,
                reinterpret_cast<const struct sockaddr*>(&reset_local), local_addrlen);
            continue;
        }
        QuicSession* target = target_sp.get();

        // Per-packet local address from pktinfo
        struct sockaddr_storage pkt_local;
        memcpy(&pkt_local, &local_addr, local_addrlen);
        extractPktinfoAddr(cmsg_buf, cmsg_len, local_addr.ss_family, &pkt_local);

        // Build ngtcp2 path with local and remote addresses
        ngtcp2_path path;
        path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&pkt_local);
        path.local.addrlen = local_addrlen;
        path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&src_addr);
        path.remote.addrlen = src_addrlen;

        // an error is reported in xsink
        target->readPacket(recv_buf, static_cast<size_t>(nread), path, xsink);
        endDispatch(fd, target, xsink, 0);
    }
#endif
}

#ifdef DEBUG
int qore_quic_test_recv_dispatch(int fd, ExceptionSink* xsink) {
    if (qore_intern_hash_process_key_check(xsink)) {
        return -1;
    }
    QoreDatagramDispatcher dispatcher;
    struct sockaddr_storage local_addr = {};
    std::vector<uint8_t> recv_buf(QUIC_RECV_BUF_SIZE);
    // no session is used: the socket has no datagram to dispatch
    return recvAndDispatchQuicPackets(fd, dispatcher, local_addr, sizeof(local_addr), recv_buf.data(),
        recv_buf.size(), nullptr, xsink);
}
#endif

// NOTE: sock->priv is accessible because these classes are friends of QoreSocketObject

// ============================================================
// SocketQuicClientPollOperation
// ============================================================

//! Connects the UDP socket of a QUIC client connection to the remote address and prepares it for QUIC
/** Connecting the socket makes getsockname() return the specific local interface address (not the wildcard), which
    ngtcp2's path validation needs, and filters the incoming datagrams to those of the peer.

    @param fd the bound UDP socket
    @param remote the remote address
    @param remote_len the size of the remote address
    @param local receives the local address
    @param local_len receives the size of the local address
    @param xsink for exceptions

    @return 0 for success, -1 if an exception was raised
*/
static int quic_client_connect_descriptor(int fd, const struct sockaddr_storage& remote, socklen_t remote_len,
        struct sockaddr_storage& local, socklen_t& local_len, ExceptionSink* xsink) {
    if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&remote), remote_len) < 0) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "UDP connect() failed");
        return -1;
    }

    // Enlarge UDP receive buffer to prevent packet drops under burst traffic.
    // QUIC sends many small datagrams; the kernel default (~208KB on Linux) is
    // easily exhausted when the server sends large responses.  1MB matches
    // common QUIC implementation defaults (e.g., Google, Cloudflare).
    // SO_RCVBUFFORCE bypasses net.core.rmem_max (requires CAP_NET_ADMIN);
    // fall back to SO_RCVBUF which is capped by rmem_max.
    {
        int rcvbuf = 1024 * 1024;
#ifdef SO_RCVBUFFORCE
        if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &rcvbuf, sizeof(rcvbuf)) < 0)
#endif
        {
            setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
        }
    }

    // Cache local address after connect — now contains the specific local
    // interface address selected by the kernel (not wildcard)
    local_len = sizeof(local);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local), &local_len) < 0) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "getsockname() failed on QUIC client socket");
        return -1;
    }
    if (enableQuicPktinfo(fd, local.ss_family) < 0) {
        printd(0, "SocketQuicClientPollOperation: enableQuicPktinfo() failed: errno=%d (%s)\n",
            errno, strerror(errno));
    }
    return 0;
}

//! Writes and sends the pending datagrams of a QUIC client session on its connected UDP socket
/** The datagrams that are not sent are kept by the session and sent before those written after them
    (QuicSession::sendPackets(), qore#7414).

    @param session the session
    @param fd the session's connected UDP socket
    @param batch the packet batch to use
    @param test_seq the number of datagrams the connection attempt produced (QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS)
    @param next_expiry receives the next timer expiry
    @param xsink for exceptions

    @return 0 on success, SOCK_POLLOUT if the socket's buffer is full, -1 on error
*/
static int quic_client_send_packets(QuicSession& session, int fd, QuicPacketBatch& batch, int& test_seq,
        ngtcp2_tstamp& next_expiry, ExceptionSink* xsink) {
    // Coalesced timer check + packet generation under a single lock; the datagrams that earlier sends did not send
    // come first (qore#7414)
    batch.clear();
    auto result = session.processTimerAndWrite(batch, xsink);
    if (result.error) {
        batch.clear();
        return -1;
    }
    next_expiry = result.next_expiry;

    if (batch.empty()) {
        ASYNC_IO_TRACE("SocketQuicClientPollOperation::sendPendingPackets EMPTY (no packets to send)\n");
        return 0;
    }

#ifdef DEBUG
    // test hook: the path of the client's last migration cannot reach the server (see
    // qore_quic_test_client_dead_next_migration(), qore#7847)
    if (qore_quic_test_client_drops_sends(session)) {
        for (int i = 0; i < batch.size(); ++i) {
            qore_dbg_quic_note_dropped_client_datagram();
        }
        batch.clear();
        return 0;
    }
    // Test hook: QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS=i[,j...] silently drops the listed datagrams of each
    // connection attempt (0-based), modelling datagrams lost on the path, and "*" drops all of them, modelling a peer
    // that receives nothing more (qore#7452); each datagram dropped is counted for
    // dbg_quic_wait_dropped_client_datagrams().  Read on every call because tests scope the variable to one case in a
    // shared test process.
    if (QoreEnvironmentValue drop_holder("QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS");
            const char* drop = drop_holder.c_str()) {
        bool drop_all = !strcmp(drop, "*");
        std::set<int> dropped;
        for (const char* p = drop_all ? "" : drop; *p; ) {
            char* end;
            long v = strtol(p, &end, 10);
            if (end == p) {
                break;
            }
            dropped.insert(static_cast<int>(v));
            p = *end == ',' ? end + 1 : end;
        }
        // the datagrams kept by an earlier send were already counted
        QuicPacketBatch passed;
        for (int i = 0; i < batch.size(); ++i) {
            if (i < result.kept) {
                passed.addPacketFrom(batch, i);
                continue;
            }
            if (drop_all || dropped.count(test_seq)) {
                qore_dbg_quic_note_dropped_client_datagram();
            } else {
                passed.addPacketFrom(batch, i);
            }
            ++test_seq;
        }
        batch.swap(passed);
        if (batch.empty()) {
            return 0;
        }
    }
#else
    (void)test_seq;
#endif

    // the datagrams not sent are kept by the session for its next write instead of being dropped: ngtcp2 counts them
    // as sent, and would recover them only with its PTO timers, with exponential backoff (qore#7414)
    [[maybe_unused]] int count = batch.size();
    QuicSendResult rc = session.sendPackets(fd, batch, nullptr, 0);
    ASYNC_IO_TRACE("SocketQuicClientPollOperation::sendPendingPackets fd=%d count=%d result=%d\n",
        fd, count, static_cast<int>(rc));
    switch (rc) {
        case QuicSendResult::Sent:
            return 0;
        case QuicSendResult::WaitWritable:
            printd(1, "SocketQuicClientPollOperation::sendPendingPackets(): QUIC send blocked (%d packets)\n",
                count);
            return SOCK_POLLOUT;
        case QuicSendResult::Backoff: {
            // no event reports when the datagrams can be sent: the operation is woken at the time to send them
            // again, and every state sends then
            ngtcp2_tstamp retry_at = session.getSendRetryAt();
            if (retry_at < next_expiry) {
                next_expiry = retry_at;
            }
            return 0;
        }
        case QuicSendResult::Error:
            break;
    }
    xsink->raiseErrnoException("QUIC-SEND-ERROR", errno, "sendto/sendmmsg() failed");
    return -1;
}

//! Receives a datagram on the connected UDP socket of a QUIC client session and gives it to the session
/** @param session the session
    @param fd the session's connected UDP socket
    @param buf the receive buffer
    @param buflen the size of the receive buffer
    @param local_addr the local address of the socket (see quic_client_connect_descriptor())
    @param local_addrlen the size of the local address
    @param refused set to true if an ICMP "port unreachable" was reported for the socket (ECONNREFUSED)
    @param received set to true if a datagram was received and given to the session
    @param xsink for exceptions

    @return 0 if a datagram was received or discarded, SOCK_POLLIN if no datagram is waiting (also after an ICMP
    refusal), -1 on error
*/
static int quic_client_recv_packet(QuicSession& session, int fd, uint8_t* buf, size_t buflen,
        struct sockaddr_storage& local_addr, socklen_t local_addrlen, bool& refused, bool& received,
        ExceptionSink* xsink) {
    // Per-thread heap scratch to reduce stack pressure (see QuicCommon.h for rationale); not static
    // thread_local objects, which would take their size from the stack of every thread (see QoreThreadScratch)
    struct ClientRecvScratch {
        struct sockaddr_storage src_addr;
        alignas(alignof(struct cmsghdr)) uint8_t cmsg_buf[QUIC_CMSG_BUF_SIZE];
    };
    QoreThreadScratch<ClientRecvScratch> scratch;
    if (!scratch) {
        xsink->raiseErrnoException("QUIC-RECV-ERROR", ENOMEM, "cannot allocate the receive buffers of this thread");
        return -1;
    }
    auto& src_addr = scratch->src_addr;
    auto& cmsg_buf = scratch->cmsg_buf;
    socklen_t src_addrlen = sizeof(src_addr);

    size_t cmsg_len = sizeof(cmsg_buf);
#ifdef DEBUG
    qore_quic_test_note_receive_fd(fd);
#endif
    ssize_t nread = recvQuicPacket(fd, buf, buflen, 0, reinterpret_cast<struct sockaddr*>(&src_addr), &src_addrlen,
        cmsg_buf, &cmsg_len);
    if (nread < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return SOCK_POLLIN;  // need to wait for read
        }
        if (errno == EMSGSIZE) {
            return 0;  // truncated datagram discarded; continue draining
        }
        if (errno == ECONNREFUSED) {
            // ICMP "port unreachable" on a connected UDP socket; see econnrefused_deadline_ns_
            refused = true;
            return SOCK_POLLIN;  // need to wait for read
        }
        xsink->raiseErrnoException("QUIC-RECV-ERROR", errno, "recvmsg() failed");
        return -1;
    }

    if (nread == 0) {
        return 0;
    }

    // Use the cached getsockname() address directly — the client socket is
    // connect()ed, so the local address is always local_addr.  Do NOT call
    // extractPktinfoAddr(): on macOS, IP_RECVDSTADDR on connected UDP sockets
    // returns 0.0.0.0 instead of the actual bound address, causing ngtcp2 path
    // validation to fail with "ignore packet from unknown path".
    ngtcp2_path path;
    path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&local_addr);
    path.local.addrlen = local_addrlen;
    path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&src_addr);
    path.remote.addrlen = src_addrlen;

    printd(5, "SocketQuicClientPollOperation::recvAndProcessPacket() received %d bytes\n", (int)nread);
    received = true;
    session.readPacket(buf, static_cast<size_t>(nread), path, xsink);
    if (*xsink) {
        return -1;
    }
    return 0;
}

//! Reads the datagrams queued on the connected UDP socket of a QUIC client handshake whose grace period after an ICMP
//! refusal has ended
/** A pass that starts after the end of the grace period reads before it fails the handshake: the peer can have
    answered before the pass, which a busy I/O thread can start late.  Unlike the reading of a pass, a refusal does not
    end the reading: its error is cleared when it is read, and the datagrams that the peer sent are queued behind it.

    @return 1 if a datagram was received and given to the session, 0 if none was, -1 on error
*/
static int quic_client_recv_after_refusal_grace(QuicSession& session, int fd, uint8_t* buf, size_t buflen,
        struct sockaddr_storage& local_addr, socklen_t local_addrlen, ExceptionSink* xsink) {
    bool any = false;
    while (true) {
        bool refused = false;
        bool received = false;
        int rc = quic_client_recv_packet(session, fd, buf, buflen, local_addr, local_addrlen, refused, received,
            xsink);
        if (rc < 0) {
            return -1;
        }
        if (received) {
            any = true;
        }
        if (rc == SOCK_POLLIN && !refused) {
            return any ? 1 : 0;
        }
    }
}

//! Sends a CONNECTION_CLOSE on the connected UDP socket of a QUIC client session that is given up, best effort
/** The peer learns at once that the connection is given up (RFC 9000 section 10.2), instead of keeping it until its
    handshake or idle timeout; nothing is sent for a session already closed
*/
static void quic_client_send_close(QuicSession& session, int fd) {
    if (session.isClosed()) {
        return;
    }
    uint8_t close_buf[1280];
    ssize_t close_len = session.writeConnectionClose(close_buf, sizeof(close_buf));
    if (close_len > 0) {
        (void)::send(fd, close_buf, static_cast<size_t>(close_len), MSG_DONTWAIT);
    }
}

//! Orders the resolved addresses of a QUIC client connection for the connection attempts (RFC 8305 section 4)
/** The addresses in a family to avoid follow the others; in each of the two groups, the families alternate, starting
    with the family of the group's first address, and the addresses of a family keep their order.
*/
static std::vector<SocketResolvedAddrInfo> quic_order_client_addrs(const std::vector<SocketResolvedAddrInfo>& addrs,
        const std::vector<int>& avoid_families) {
    std::vector<SocketResolvedAddrInfo> rv;
    rv.reserve(addrs.size());
    auto interleave = [&rv](const std::vector<const SocketResolvedAddrInfo*>& group) {
        if (group.empty()) {
            return;
        }
        std::vector<const SocketResolvedAddrInfo*> first;
        std::vector<const SocketResolvedAddrInfo*> other;
        for (const SocketResolvedAddrInfo* ai : group) {
            (ai->family == group.front()->family ? first : other).push_back(ai);
        }
        for (size_t i = 0; i < first.size() || i < other.size(); ++i) {
            if (i < first.size()) {
                rv.push_back(*first[i]);
            }
            if (i < other.size()) {
                rv.push_back(*other[i]);
            }
        }
    };
    std::vector<const SocketResolvedAddrInfo*> preferred;
    std::vector<const SocketResolvedAddrInfo*> avoided;
    for (const SocketResolvedAddrInfo& ai : addrs) {
        bool avoid = std::find(avoid_families.begin(), avoid_families.end(), ai.family) != avoid_families.end();
        (avoid ? avoided : preferred).push_back(&ai);
    }
    interleave(preferred);
    interleave(avoided);
    return rv;
}

SocketQuicClientPollOperation::SocketQuicClientPollOperation(
    ExceptionSink* xsink, QoreSocketObject* sock,
    const char* host, uint16_t port, int family,
    int64_t handshake_timeout_ns,
    bool bind_unbound, std::vector<int> avoid_families, bool http_client)
    : SocketPollSocketOperationBase(sock), host(host), service(std::to_string(port)),
      handshake_timeout_ns_(handshake_timeout_ns), port_(port), family_(q_get_af(family)),
      bind_unbound_(bind_unbound), avoid_families_(std::move(avoid_families)),
      sandbox_manager_(qore_socket_ref_policy_sandbox_manager()) {
    if (http_client) {
        sock->priv->takeHttpHandshakeCredentials(client_cert, client_pk);
    }
    AutoLocker al(sock->priv->m);
    close_requested_at_create_ = sock->priv->socket->priv->pre_close_interrupt_fired.load(std::memory_order_acquire);

    // Validate socket; an unbound socket is bound once the remote address is resolved (see initializeResolved())
    if (bind_unbound_) {
        if (sock->priv->checkValid(xsink) || !sock->priv->socket->priv->isOpen()) {
            return;
        }
    } else if (sock->priv->checkOpen(xsink)) {
        return;
    }
    if (sock->priv->socket->priv->stype != SOCK_DGRAM) {
        xsink->raiseException("QUIC-ERROR", "QUIC requires a UDP (SOCK_DGRAM) socket; this socket has type %d",
            sock->priv->socket->priv->stype);
        return;
    }
}

SocketQuicClientPollOperation::~SocketQuicClientPollOperation() {
    // the argument of a QUIC connection error holds plain values only
    race_arg_.discard(nullptr);
}

QoreHashNode* SocketQuicClientPollOperation::getResolverPollInfo(ExceptionSink* xsink) const {
    std::vector<std::pair<int, int>> extra_fds;
    resolver->getExtraFds(extra_fds);
    ReferenceHolder<QoreHashNode> rv(getSocketPollInfoHash(xsink, 0, extra_fds), xsink);
    if (*xsink) {
        return nullptr;
    }
    int poll_timeout_ms = resolver->getPollTimeoutMs();
    rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
    return rv.release();
}

QoreHashNode* SocketQuicClientPollOperation::continueResolve(ExceptionSink* xsink) {
    if (!resolver) {
        // a UDP socket that is already bound can only reach addresses in its own family, so without an explicit
        // family the target is resolved in the family of the socket; otherwise a host with addresses in both
        // families could resolve to an address the socket cannot connect to
        int family = family_;
        if (family == AF_UNSPEC) {
            AutoLocker al(sock->priv->m);
            if (sock->priv->socket && sock->priv->socket->priv->isOpen()) {
                int sfamily = sock->priv->socket->priv->sfamily;
                if (sfamily == AF_INET || sfamily == AF_INET6) {
                    family = sfamily;
                }
            }
        }
        resolver = std::make_unique<QoreCaresAddrInfoResolver>(host, service, family, SOCK_DGRAM, 0);
    }

    int rc = resolver->continuePoll(xsink);
    if (*xsink || rc < 0) {
        return nullptr;
    }
    if (rc) {
        return getResolverPollInfo(xsink);
    }

    if (initializeResolved(xsink)) {
        return nullptr;
    }
    return nullptr;
}

int SocketQuicClientPollOperation::initializeResolved(ExceptionSink* xsink) {
    const std::vector<SocketResolvedAddrInfo>& addrs = resolver->getAddresses();
    if (addrs.empty()) {
        xsink->raiseException("QUIC-ERROR", "could not resolve remote address '%s:%s'",
            qore_msg_host_text(host).c_str(), qore_msg_text(service.c_str()).c_str());
        return -1;
    }

    std::vector<SocketResolvedAddrInfo> ordered = quic_order_client_addrs(addrs, avoid_families_);
    resolver.reset();

    if (ordered.size() > 1) {
        AutoLocker al(sock->priv->m);
        if (sock->priv->checkValid(xsink)) {
            return -1;
        }
        // an unbound socket races connection attempts to the addresses (RFC 8305); a bound socket can only use the
        // first address, as it was resolved in the socket's family
        if (bind_unbound_ && !sock->priv->socket->priv->isOpen()) {
            race_addrs_ = std::move(ordered);
            race_next_ = 0;
            // the connect timeout applies to the race as a whole
            if (handshake_timeout_ns_ > 0) {
                handshake_deadline_ns_ = QuicSession::timestamp() + handshake_timeout_ns_;
            }
            return 0;
        }
    }

    const SocketResolvedAddrInfo& ai = ordered.front();
    // the remote address is checked after resolution, so a name resolving to a blocked network is denied; a
    // connection migration later only changes the local address
    if (sandbox_manager_ && !sandbox_manager_->checkNetworkAccess(host.c_str(),
            reinterpret_cast<const struct sockaddr*>(&ai.addr), ai.addrlen, QSEC_NET_UDP, xsink)) {
        return -1;
    }
    memcpy(&remote_addr_, &ai.addr, ai.addrlen);
    remote_addrlen_ = ai.addrlen;
    int family = ai.family;
    address_family_.store(family, std::memory_order_release);

    AutoLocker al(sock->priv->m);
    if (sock->priv->checkValid(xsink)) {
        return -1;
    }
    // an unbound socket closed while the host name was resolved is not bound (see closeRequested())
    if (bind_unbound_ && !sock->priv->socket->priv->isOpen() && closeRequested()) {
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return -1;
    }
    // a socket that is opened here is not left behind, open and unconnected, by a failure below: sandboxed code that
    // holds the Socket could use it as a UDP socket of its own (qore#9158)
    struct OpenedSocketGuard {
        qore_socket_private* sp;
        bool armed = false;
        ~OpenedSocketGuard() {
            if (armed) {
                sp->prepareForClose();
                sp->close();
            }
        }
    } opened_guard{sock->priv->socket->priv};
    if (bind_unbound_ && !sock->priv->socket->priv->isOpen()) {
        if (openUnboundLocked(family, xsink)) {
            return -1;
        }
        opened_guard.armed = true;
    }
    if (sock->priv->checkOpen(xsink)) {
        return -1;
    }
    if (sock->priv->socket->priv->stype != SOCK_DGRAM) {
        xsink->raiseException("QUIC-ERROR", "QUIC requires a UDP (SOCK_DGRAM) socket; this socket has type %d",
            sock->priv->socket->priv->stype);
        return -1;
    }

    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    if (quic_client_connect_descriptor(fd, remote_addr_, remote_addrlen_, local_addr_, local_addrlen_, xsink)) {
        return -1;
    }

    // the connection leads to the remote address; a connection migration later changes only the local address
    {
        std::shared_ptr<QoreConnectionDestinations> d = std::make_shared<QoreConnectionDestinations>();
        d->add(host.c_str(), reinterpret_cast<const struct sockaddr*>(&remote_addr_), remote_addrlen_, QSEC_NET_UDP);
        sock->priv->socket->priv->setConnectedDestinations(std::move(d));
    }

    // Set non-blocking guard flag on QoreSocketObject
    if (sock->priv->setNonBlock(xsink)) {
        return -1;
    }
    set_non_block = true;

    // Set OS-level non-blocking mode on the fd — required because QUIC uses
    // raw recvfrom()/sendto() on the UDP socket, bypassing Qore's timeout-based
    // poll wrappers.  Without this, recvfrom() blocks indefinitely.
    if (sock->priv->socket->priv->set_non_blocking(true, xsink)) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }

    setSession(createSessionLocked(local_addr_, local_addrlen_, remote_addr_, remote_addrlen_, /*enable_0rtt=*/true,
        xsink));
    if (*xsink || !quic_session) {
        qore_socket_poll_claim::releaseLocked(this);
        return -1;
    }

    // Store the session on qore_socket_private for access via Socket QPP methods
    sock->priv->socket->priv->addQuicSession(quic_session);

    // Record the absolute handshake deadline (if a connect_timeout was supplied).
    // Without this, a stalled QUIC handshake over UDP has no transport-level
    // deadline (unlike TCP where the OS eventually returns ETIMEDOUT) — only
    // the outer request_timeout would bound it.
    if (handshake_timeout_ns_ > 0) {
        handshake_deadline_ns_ = QuicSession::timestamp() + handshake_timeout_ns_;
    }

    opened_guard.armed = false;
    qcs_state = QCS::HANDSHAKE_SEND;
    return 0;
}

std::shared_ptr<QuicSession> SocketQuicClientPollOperation::createSessionLocked(const struct sockaddr_storage& local,
        socklen_t local_len, const struct sockaddr_storage& remote, socklen_t remote_len, bool enable_0rtt,
        ExceptionSink* xsink) {
    // Create QUIC session with actual socket addresses; pass through the
    // socket's ssl_verify_mode so SSL_CTX_set_verify() enforces verification;
    // enable 0-RTT for reconnections with cached session tickets.
    // A credential supplied for this handshake never becomes a credential on the reusable socket.
    // The session reads the trust configuration of the socket only here; it marks data received on the socket
    // (qore_socket_private::markDataReceived()) while it lives, which a session of a connection attempt of the
    // race does too, as the operation keeps the socket while the attempts live
    // The verification mode is that set on the socket, or the process-wide TLS verification mode if the socket does
    // not set one (qore#8721); it is also part of the key of the session tickets, so that a session that was not
    // verified is never resumed by a connection that verifies the peer; a certificate pinned on the socket gives
    // SSL_VERIFY_PEER, needs no host name, and its digest is part of the key as well (qore#8723)
    bool from_global;
    int verify_mode = sock->priv->socket->priv->getClientSslVerifyMode(from_global);
    if (from_global && host.empty()) {
        xsink->raiseException("SOCKET-SSL-ERROR", "the QUIC client connection has no target host name, so the "
            "certificate of the peer cannot be verified for its host as the process-wide TLS verification mode "
            "TlsVerifyMode::Strict requires; set the verification of the connection explicitly, or see "
            "set_global_tls_verify_mode()");
        return nullptr;
    }
    std::shared_ptr<QuicSession> session = QuicSession::createClient(sock->priv->socket->priv, xsink, host.c_str(),
        port_, reinterpret_cast<const struct sockaddr*>(&local), local_len,
        reinterpret_cast<const struct sockaddr*>(&remote), remote_len,
        verify_mode,
        enable_0rtt,
        client_cert ? *client_cert : sock->priv->cert, client_pk ? *client_pk : sock->priv->pk);
    if (*xsink || !session) {
        return nullptr;
    }
    // a request that the peer does not answer at all ends at the connect timeout, not at the idle timeout
    // (qore#6930)
    session->setPeerResponseTimeout(handshake_timeout_ns_ > 0 ? (uint64_t)handshake_timeout_ns_
        : QuicSession::QUIC_DEFAULT_PEER_RESPONSE_TIMEOUT_NS);
    return session;
}

QoreHashNode* SocketQuicClientPollOperation::continueRace(ExceptionSink* xsink) {
    assert(qcs_state == QCS::NONE && !race_addrs_.empty());
    // a socket closed while the attempts race is not given a descriptor (see closeRequested())
    if (closeRequested()) {
        releaseAttempts();
        race_addrs_.clear();
        qcs_state = QCS::CLOSED;
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return nullptr;
    }
    // each pass either starts an attempt or removes one, so the loop ends
    while (true) {
        int64_t now = static_cast<int64_t>(QuicSession::timestamp());
        // the connect timeout applies to the race as a whole: every attempt still running fails
        if (handshake_deadline_ns_ > 0 && now >= handshake_deadline_ns_) {
            while (!attempts_.empty()) {
                ExceptionSink ax;
                ax.raiseException("QUIC-HANDSHAKE-TIMEOUT",
                    "QUIC handshake did not complete within the configured connect_timeout");
                recordRaceError(ax, attempts_.back()->family);
                removeAttempt(attempts_.size() - 1);
            }
            race_next_ = race_addrs_.size();
            failRace(xsink);
            return nullptr;
        }

        // an attempt is started when none runs, or when the connection attempt delay since the last one has passed
        while (race_next_ < race_addrs_.size() && (attempts_.empty() || now >= race_next_start_ns_)) {
            const SocketResolvedAddrInfo& ai = race_addrs_[race_next_++];
            ExceptionSink ax;
            if (startAttempt(ai, &ax)) {
                recordRaceError(ax, ai.family);
                continue;
            }
            race_next_start_ns_ = now + QUIC_HE_CONNECTION_ATTEMPT_DELAY_NS;
            break;
        }
        if (attempts_.empty()) {
            failRace(xsink);
            return nullptr;
        }

        bool failed = false;
        for (size_t i = 0; i < attempts_.size();) {
            QuicConnectAttempt& a = *attempts_[i];
            ExceptionSink ax;
            int rc = serviceAttempt(a, &ax);
            if (rc > 0) {
#ifdef DEBUG
                // a test closes the socket here, before the socket takes the winner over
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::Http3RaceWinner, nullptr);
#endif
                adoptWinner(i, xsink);
                return nullptr;
            }
            if (rc < 0) {
                recordRaceError(ax, a.family);
                removeAttempt(i);
                failed = true;
                continue;
            }
            ++i;
        }
        if (!failed) {
            return getRacePollInfo(xsink);
        }
        // the next attempt is started at once when an attempt has failed
        race_next_start_ns_ = now;
    }
}

int SocketQuicClientPollOperation::startAttempt(const SocketResolvedAddrInfo& ai, ExceptionSink* xsink) {
    // the remote address is checked for each attempt, so a name resolving to a blocked network is denied
    if (sandbox_manager_ && !sandbox_manager_->checkNetworkAccess(host.c_str(),
            reinterpret_cast<const struct sockaddr*>(&ai.addr), ai.addrlen, QSEC_NET_UDP, xsink)) {
        return -1;
    }

    std::unique_ptr<QuicConnectAttempt> a = std::make_unique<QuicConnectAttempt>();
    a->family = ai.family;
    memcpy(&a->remote_addr, &ai.addr, ai.addrlen);
    a->remote_addrlen = ai.addrlen;

    int fd = qore_socket_cloexec_nonblock(ai.family, SOCK_DGRAM, 0);
    if (fd == QORE_INVALID_SOCKET) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "cannot create the UDP socket of a QUIC connection attempt");
        return -1;
    }
    // an owned descriptor from the start: the I/O thread polls it as an extra fd of the operation, and the attempt
    // gives it up on every path
    try {
        a->owned = qore_owned_descriptor_create(fd);
    } catch (...) {
        qore_socket_private::closeDescriptor(fd);
        throw;
    }
    a->fd = fd;

    // no bind: connect() gives the socket the local address of the route and a port of its own (see
    // openUnboundLocked())

    if (quic_client_connect_descriptor(fd, a->remote_addr, a->remote_addrlen, a->local_addr, a->local_addrlen,
            xsink)) {
        return -1;
    }

    {
        AutoLocker al(sock->priv->m);
        if (sock->priv->checkValid(xsink)) {
            return -1;
        }
        // a full handshake: see createSessionLocked()
        a->session = createSessionLocked(a->local_addr, a->local_addrlen, a->remote_addr, a->remote_addrlen,
            /*enable_0rtt=*/false, xsink);
    }
    if (*xsink) {
        return -1;
    }
    if (!a->session) {
        xsink->raiseException("QUIC-ERROR", "cannot create the QUIC session of a connection attempt to %s:%u",
            qore_msg_host_text(host).c_str(), static_cast<unsigned>(port_));
        return -1;
    }
    printd(5, "SocketQuicClientPollOperation::startAttempt() %s:%s family %s fd %d\n", host.c_str(),
        service.c_str(), q_af_to_str(ai.family), fd);
    attempts_.push_back(std::move(a));
    return 0;
}

int SocketQuicClientPollOperation::serviceAttempt(QuicConnectAttempt& a, ExceptionSink* xsink) {
    int64_t now = static_cast<int64_t>(QuicSession::timestamp());
    ngtcp2_tstamp next_expiry;
    int rv;
    if (a.econnrefused_deadline_ns && now >= a.econnrefused_deadline_ns) {
        // the grace period of an ICMP refusal has ended: the attempt fails only if no datagram of the peer arrived
        // before this pass (see quic_client_recv_after_refusal_grace())
        int rrv = quic_client_recv_after_refusal_grace(*a.session, a.fd, recv_buf_, sizeof(recv_buf_), a.local_addr,
            a.local_addrlen, xsink);
        if (rrv < 0) {
            return -1;
        }
        if (!rrv) {
            xsink->raiseException("QUIC-CONNECT-REFUSED",
                "QUIC handshake target %s:%u refused datagrams (ICMP port unreachable) and did not recover within "
                "%lld ms; peer UDP port appears closed", qore_msg_host_text(host).c_str(),
                static_cast<unsigned>(port_), (long long)(a.econnrefused_grace_ns / 1000000LL));
            return -1;
        }
        // the peer answers: the refusal is forgotten; nothing is sent before the datagrams read are checked below,
        // as in a pass that receives them
        a.refused = false;
        a.econnrefused_deadline_ns = 0;
    } else {
        rv = quic_client_send_packets(*a.session, a.fd, pkt_batch_, a.test_datagram_seq, next_expiry, xsink);
        if (rv < 0) {
            return -1;
        }
    }
    while (true) {
        bool received = false;
#ifdef DEBUG
        // test hook: see quic_test_inject_refusal()
        if (quic_test_inject_refusal(a.test_refusal_injected)) {
            a.refused = true;
            break;
        }
#endif
        int rrv = quic_client_recv_packet(*a.session, a.fd, recv_buf_, sizeof(recv_buf_), a.local_addr,
            a.local_addrlen, a.refused, received, xsink);
        if (rrv < 0) {
            return -1;
        }
        if (received) {
            // the peer answers: an earlier refusal is forgotten
            a.refused = false;
            a.econnrefused_deadline_ns = 0;
        }
        if (rrv == SOCK_POLLIN) {
            break;
        }
    }

    // a connection closed during its handshake, by a CONNECTION_CLOSE of the peer for example; see continuePoll()
    if (a.session->isClosed()) {
        // a connection that closed itself because the peer sent nothing reached no server
        QuicSession::CloseReason reason = a.session->getCloseReason();
        if (reason == QuicSession::CloseReason::Unresponsive || reason == QuicSession::CloseReason::Idle) {
            xsink->raiseException("QUIC-HANDSHAKE-TIMEOUT", "QUIC handshake with %s:%u did not complete: the peer "
                "sent nothing within the connect timeout", qore_msg_host_text(host).c_str(),
                static_cast<unsigned>(port_));
            return -1;
        }
        // the peer's error tells a refused client certificate (a TLS alert) from other closes (qore#8896)
        xsink->raiseExceptionArg("QUIC-HANDSHAKE-ERROR", a.session->getPeerTlsAlertArg(),
            "QUIC handshake failed: connection closed by peer: %s", a.session->describeCloseError().c_str());
        return -1;
    }
    if (a.session->isHandshakeComplete()) {
        return 1;
    }

    if (a.refused && !a.econnrefused_deadline_ns) {
        // a refused attempt fails at once while another attempt can still connect; the last one waits for the grace
        // period (see econnrefused_deadline_ns_)
        if (attempts_.size() > 1 || race_next_ < race_addrs_.size()) {
            xsink->raiseException("QUIC-CONNECT-REFUSED",
                "QUIC handshake target %s:%u refused datagrams (ICMP port unreachable); peer UDP port appears closed",
                qore_msg_host_text(host).c_str(), static_cast<unsigned>(port_));
            return -1;
        }
        a.econnrefused_grace_ns = quic_econnrefused_grace_ns();
        a.econnrefused_deadline_ns = now + a.econnrefused_grace_ns;
    }

    // the datagrams that the received ones caused, such as acknowledgements
    rv = quic_client_send_packets(*a.session, a.fd, pkt_batch_, a.test_datagram_seq, next_expiry, xsink);
    if (rv < 0) {
        return -1;
    }
    a.want_write = rv == SOCK_POLLOUT;
    a.next_expiry = next_expiry;
    return 0;
}

int SocketQuicClientPollOperation::adoptWinner(size_t idx, ExceptionSink* xsink) {
    assert(idx < attempts_.size());
    std::unique_ptr<QuicConnectAttempt> w = std::move(attempts_[idx]);
    attempts_.erase(attempts_.begin() + idx);
    // the losers are given up first; the winner is released with its descriptor on an error below
    releaseAttempts();
    race_addrs_.clear();
    race_next_ = 0;

    printd(5, "SocketQuicClientPollOperation::adoptWinner() %s:%s family %s fd %d\n", host.c_str(),
        service.c_str(), q_af_to_str(w->family), w->fd);

    AutoLocker al(sock->priv->m);
    // a rejected winner is closed: the peer is told, as for the attempts given up
    auto reject = [this, &w] () {
        qcs_state = QCS::CLOSED;
        if (w->session && w->fd >= 0) {
            quic_client_send_close(*w->session, w->fd);
        }
    };
    if (sock->priv->checkValid(xsink)) {
        reject();
        return -1;
    }
    qore_socket_private* spriv = sock->priv->socket->priv;
    // a socket closed while the attempts raced is not given a descriptor; the check and the adoption are made under
    // the socket's lock, and a close that follows them closes the descriptor adopted
    if (closeRequested() || spriv->isOpen()) {
        reject();
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return -1;
    }
    memcpy(&local_addr_, &w->local_addr, w->local_addrlen);
    local_addrlen_ = w->local_addrlen;
    memcpy(&remote_addr_, &w->remote_addr, w->remote_addrlen);
    remote_addrlen_ = w->remote_addrlen;
    test_datagram_seq_ = w->test_datagram_seq;
    // the connection leads to the remote address; a connection migration later changes only the local address
    std::shared_ptr<QoreConnectionDestinations> d = std::make_shared<QoreConnectionDestinations>();
    d->add(host.c_str(), reinterpret_cast<const struct sockaddr*>(&remote_addr_), remote_addrlen_, QSEC_NET_UDP);
    if (sock->priv->setNonBlock(xsink)) {
        reject();
        return -1;
    }
    set_non_block = true;
    // the socket takes the winner's descriptor over; the holds of the I/O threads that have it registered as an extra
    // fd count as uses of the socket's descriptor
    spriv->adoptDatagramDescriptor(w->fd, w->owned, w->family);
    w->fd = -1;
    address_family_.store(w->family, std::memory_order_release);
    spriv->setConnectedDestinations(std::move(d));

    setSession(std::move(w->session));
    spriv->addQuicSession(quic_session);
    handshake_completed_.store(true, std::memory_order_release);
    qcs_state = QCS::SETUP_HTTP3;
    return 0;
}

void SocketQuicClientPollOperation::recordRaceError(ExceptionSink& ax, int family) {
    assert(ax);
    // copied before the exception is cleared: the helpers can refer to the exception's strings
    std::string new_err;
    std::string new_desc;
    {
        QoreStringValueHelper err(ax.getExceptionErr());
        QoreStringValueHelper desc(ax.getExceptionDesc());
        new_err = err->empty() ? "QUIC-ERROR" : err->c_str();
        new_desc = desc->c_str();
    }
    // the argument is kept with the error: a refused certificate is told apart from a failed connection by its
    // ssl_verify_error, so a caller does not retry a connection that would be refused again
    ValueHolder new_arg(ax.getExceptionArg().refSelf(), nullptr);
    ax.clear();
    // the handshake of a failed attempt never completed: a completed one wins the race
    bool unreached = quic_is_unreached_error(new_err.c_str(), false);
    printd(5, "SocketQuicClientPollOperation::recordRaceError() %s:%s family %s: %s: %s\n", host.c_str(),
        service.c_str(), q_af_to_str(family), new_err.c_str(), new_desc.c_str());
    if (race_err_.empty() || !unreached || race_err_unreached_) {
        race_err_ = std::move(new_err);
        race_desc_ = std::move(new_desc);
        race_arg_.discard(nullptr);
        race_arg_ = new_arg.release();
        race_err_unreached_ = unreached;
        race_err_family_ = family;
    }
}

void SocketQuicClientPollOperation::failRace(ExceptionSink* xsink) {
    assert(attempts_.empty());
    race_addrs_.clear();
    race_next_ = 0;
    qcs_state = QCS::CLOSED;
    address_family_.store(race_err_family_, std::memory_order_release);
    if (race_err_.empty()) {
        // not reached: every pass that ends the race records the error of an attempt first
        xsink->raiseException("QUIC-ERROR", "no QUIC connection attempt could be made to %s:%u",
            qore_msg_host_text(host).c_str(), static_cast<unsigned>(port_));
        return;
    }
    QoreValue arg = race_arg_;
    race_arg_ = QoreValue();
    xsink->raiseExceptionArg(race_err_.c_str(), arg, new QoreStringNode(race_desc_));
}

QoreHashNode* SocketQuicClientPollOperation::getRacePollInfo(ExceptionSink* xsink) const {
    std::vector<std::pair<int, int>> fds;
    fds.reserve(attempts_.size());
    ngtcp2_tstamp expiry = UINT64_MAX;
    for (const std::unique_ptr<QuicConnectAttempt>& a : attempts_) {
        fds.emplace_back(a->fd, SOCK_POLLIN | (a->want_write ? SOCK_POLLOUT : 0));
        if (a->next_expiry < expiry) {
            expiry = a->next_expiry;
        }
    }
    // the operation's socket has no descriptor while the attempts race
    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, 0, fds), xsink);
    if (!poll_info) {
        return nullptr;
    }
    setPollTimeoutFromExpiry(*poll_info, expiry, xsink);
    for (const std::unique_ptr<QuicConnectAttempt>& a : attempts_) {
        clampPollTimeoutToDeadline(*poll_info, a->econnrefused_deadline_ns, xsink);
    }
    clampPollTimeoutToDeadline(*poll_info, handshake_deadline_ns_, xsink);
    if (race_next_ < race_addrs_.size()) {
        clampPollTimeoutToDeadline(*poll_info, race_next_start_ns_, xsink);
    }
    return poll_info.release();
}

void SocketQuicClientPollOperation::removeAttempt(size_t idx) {
    assert(idx < attempts_.size());
    std::unique_ptr<QuicConnectAttempt> a = std::move(attempts_[idx]);
    attempts_.erase(attempts_.begin() + idx);
    // best effort: the peer learns at once that the attempt is given up (RFC 9000 section 10.2), instead of keeping
    // the connection until its handshake times out
    if (a->session && a->fd >= 0) {
        quic_client_send_close(*a->session, a->fd);
    }
    // the descriptor is released with the attempt
}

int SocketQuicClientPollOperation::openUnboundLocked(int family, ExceptionSink* xsink) {
    // the socket is not bound: connect() binds it implicitly, to the local address of the route to the server and a
    // port that no other socket has (as with the socket of a connection migration), so it is a connected client socket
    // from the start and never a bound, unconnected UDP socket that code with the Socket could receive from; with
    // SO_REUSEADDR concurrent clients can get the same ephemeral port on Linux, which makes server replies ambiguous,
    // so none is set (qore#9158)
    if (sock->priv->socket->priv->openINET(family, SOCK_DGRAM, 0)) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "cannot create the UDP socket of the QUIC connection to %s:%s",
            qore_msg_host_text(host).c_str(), qore_msg_text(service.c_str()).c_str());
        return -1;
    }
    return 0;
}

const char* SocketQuicClientPollOperation::getStateImpl() const {
    switch (qcs_state) {
        case QCS::NONE: return resolver ? "resolving" : (race_addrs_.empty() ? "initializing" : "connecting");
        case QCS::HANDSHAKE_SEND: return "handshake-send";
        case QCS::HANDSHAKE_RECV: return "handshake-recv";
        case QCS::SETUP_HTTP3: return "setup-http3";
        case QCS::READING: return "reading";
        case QCS::RESPONSE_READY: return "response-ready";
        case QCS::CLOSED: return "closed";
        default: return "unknown";
    }
}

QoreValue SocketQuicClientPollOperation::getOutput() const {
    if (!cached_stream) {
        return QoreValue();
    }

    // the I/O thread takes the output after continuePoll() released the poll lock, and an abort on another thread can
    // release the session meanwhile: the session is read with its own lock and kept by the reference (qore#9552)
    std::shared_ptr<QuicSession> session = getSession();
#ifdef DEBUG
    // a test can hold the thread here while another thread aborts the operation (qore#9552)
    if (qore_dbg_quic_client_output_hold_armed.load(std::memory_order_relaxed)) {
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClientOutput, sock);
    }
#endif

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    h->setKeyValue("session_id", session ? session->getSessionId() : (int64_t)0, nullptr);
    h->setKeyValue("status_code", cached_stream->status_code, nullptr);
    h->setKeyValue("method", new QoreStringNode(cached_stream->method), nullptr);
    h->setKeyValue("path", new QoreStringNode(cached_stream->path), nullptr);
    h->setKeyValue("stream_id", cached_stream->stream_id, nullptr);

    if (!cached_stream->error_message.empty()) {
        // Use a more specific error code for peer-reset streams; keep
        // QUIC-BODY-TOO-LARGE for the request-body-exceeded case (legacy).
        const char* err_code = "QUIC-STREAM-ERROR";
        if (cached_stream->request_rejected) {
            // the peer did not process the request; it can be sent again on another connection
            err_code = "HTTP3-REQUEST-REJECTED";
        } else if (cached_stream->header_too_large) {
            err_code = "HTTP-HEADER-TOO-LARGE";
        } else if (cached_stream->too_many_interim_responses) {
            err_code = "HTTP3-RECV-ERROR";
        } else if (cached_stream->body_too_large) {
            err_code = "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE";
        } else if (cached_stream->error_message.find("exceeded maximum size")
                != std::string::npos) {
            err_code = "QUIC-BODY-TOO-LARGE";
        } else if (cached_stream->error_message.find("peer reset")
                != std::string::npos) {
            err_code = "QUIC-STREAM-RESET";
        }
        h->setKeyValue("err", new QoreStringNode(err_code), nullptr);
        h->setKeyValue("desc", new QoreStringNode(cached_stream->error_message), nullptr);
        // whether an earlier output of the response delivered its header: the HTTP/3 client delivers the header of
        // a streaming response with the data received before a reset if not (qore#8140); a stream can be marked as
        // streaming after its outputs were taken (ex: a tunnel), so the flag is given for every stream
        h->setKeyValue("headers_delivered", cached_stream->headers_delivered, nullptr);
    }

    // Headers
    ReferenceHolder<QoreHashNode> headers(new QoreHashNode(autoTypeInfo), nullptr);
    for (const auto& hdr : cached_stream->headers) {
        if (hdr.second.size() == 1) {
            headers->setKeyValue(hdr.first.c_str(), qore_http_field_value_string(hdr.second[0].data(),
                hdr.second[0].size()), nullptr);
        } else {
            ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), nullptr);
            for (const auto& v : hdr.second) {
                values->push(qore_http_field_value_string(v.data(), v.size()), nullptr);
            }
            headers->setKeyValue(hdr.first.c_str(), values.release(), nullptr);
        }
    }
    h->setKeyValue("headers", headers.release(), nullptr);

    // Body
    if (!cached_stream->body.empty()) {
        SimpleRefHolder<BinaryNode> body(new BinaryNode());
        body->append(cached_stream->body.data(), cached_stream->body.size());
        h->setKeyValue("body", body.release(), nullptr);
    }

    // Trailers (RFC 9114 section 4.1; qore#9721)
    if (!cached_stream->trailers.empty()) {
        ReferenceHolder<QoreHashNode> trailers(new QoreHashNode(autoTypeInfo), nullptr);
        for (const auto& t : cached_stream->trailers) {
            if (t.second.empty()) {
                continue;
            }
            if (t.second.size() == 1) {
                trailers->setKeyValue(t.first.c_str(), qore_http_field_value_string(t.second[0].data(),
                    t.second[0].size()), nullptr);
            } else {
                ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), nullptr);
                for (const auto& v : t.second) {
                    values->push(qore_http_field_value_string(v.data(), v.size()), nullptr);
                }
                trailers->setKeyValue(t.first.c_str(), values.release(), nullptr);
            }
        }
        if (!trailers->empty()) {
            h->setKeyValue("trailers", trailers.release(), nullptr);
        }
    }

    // Flag whether response is complete.  Currently always true for client
    // poll operations because takeCompletedStream() only returns streams
    // after markStreamComplete() sets body_complete=true.  Kept as a
    // dynamic value for forward compatibility with incremental delivery.
    h->setKeyValue("end_stream", cached_stream->body_complete, nullptr);

    // Consume the cached stream so subsequent calls return NOTHING
    cached_stream.reset();

    return h.release();
}

int SocketQuicClientPollOperation::sendPendingPackets(
    ngtcp2_tstamp& next_expiry, ExceptionSink* xsink) {
#ifdef DEBUG
    // a test checks that a read pass that processed the peer's CONNECTION_CLOSE sends nothing more (qore#9267); the
    // check costs a lock of the session per send in debug builds only
    if (quic_session && quic_session->isClosed()) {
        qore_dbg_h3_client_closed_sends.fetch_add(1, std::memory_order_relaxed);
    }
    // a test can hold the thread after the send and before the datagrams sent are removed from the batch (qore#9552)
    QuicTestClientSending sending(sock);
#endif
    return quic_client_send_packets(*quic_session, qore_socket_ops(sock->priv->socket).getDescriptor(), pkt_batch_,
        test_datagram_seq_, next_expiry, xsink);
}

int SocketQuicClientPollOperation::recvAndProcessPacket(ExceptionSink* xsink) {
    bool refused = false;
    bool received = false;
    int rc = quic_client_recv_packet(*quic_session, qore_socket_ops(sock->priv->socket).getDescriptor(), recv_buf_,
        sizeof(recv_buf_), local_addr_, local_addrlen_, refused, received, xsink);
    if (refused) {
        // ICMP "port unreachable" on a connected UDP socket.  Linux
        // rate-limits ICMP unreachable messages (~1/sec/peer), so a closed
        // UDP port produces exactly one ECONNREFUSED on recv even though
        // every retransmit triggers a fresh ICMP — counting consecutive
        // refusals therefore can't distinguish a permanently closed port
        // from a momentary bind race.  Instead, on the first refusal
        // arm a short grace deadline; if the handshake hasn't progressed
        // by then, continuePoll() fails the op with QUIC-CONNECT-REFUSED.
        // A successful recv (handshake response from a peer that recovered)
        // disarms the deadline.  Without this, a closed peer port (e.g.,
        // Alt-Svc h3=":1" with nothing listening) burns the entire
        // connect_timeout retransmitting Initials that will never be
        // answered.
        if (econnrefused_deadline_ns_ == 0
            && (qcs_state == QCS::HANDSHAKE_SEND
                || qcs_state == QCS::HANDSHAKE_RECV)) {
            econnrefused_grace_ns_ = quic_econnrefused_grace_ns();
            econnrefused_deadline_ns_ = QuicSession::timestamp() + econnrefused_grace_ns_;
        }
    } else if (received) {
        // Successful recv: peer is responsive — disarm the unreachable deadline.
        econnrefused_deadline_ns_ = 0;
    }
    return rc;
}

QoreHashNode* SocketQuicClientPollOperation::trySetupEarlyHttp3(ExceptionSink* xsink) {
    if (!quic_session->isEarlyDataReady() || quic_session->isHttp3Ready()) {
        return nullptr;  // no-op: not attempting 0-RTT or already set up
    }
    quic_session->setupHttp3(xsink);
    if (*xsink) {
        return nullptr;
    }
    // Flush HTTP/3 setup frames as 0-RTT packets
    ngtcp2_tstamp h3_expiry;
    int srv = sendPendingPackets(h3_expiry, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (srv == SOCK_POLLOUT) {
        // Partial send — caller should yield for write readiness
        ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLOUT), xsink);
        if (poll_info) {
            setPollTimeoutFromExpiry(*poll_info, h3_expiry, xsink);
        }
        return poll_info.release();
    }
    return nullptr;
}

// Client QUIC: clean up session and close the dedicated UDP socket.
// Unlike SocketQuicServerPollOperation (shared socket, many sessions),
// client connections own their UDP socket — it must be closed to prevent
// fd leaks.
void SocketQuicClientPollOperation::abort(ExceptionSink* xsink) {
    std::shared_ptr<QuicSession> session_to_cleanup;
    int64_t session_id_to_remove = 0;
#ifdef DEBUG
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClientAbortLock, sock);
#endif
    {
        // the abort can run on any thread (Http3ClientPollOperationPriv::abort()): with the poll lock, it runs before
        // or after a pass of the thread that drives the operation, whose packet batch, connection attempts and
        // session it uses, not during one (qore#9552)
        std::lock_guard<std::mutex> poll_lock(poll_mtx_);
        // the connection attempts of an address family race that has no winner yet are given up
        releaseAttempts();
        // Drain any pending stream data BEFORE sending CONNECTION_CLOSE.
        // submitQuicRequestNoWake() queues stream data without producing UDP
        // datagrams; the corresponding WakeSocket command may still be
        // pending in this thread's cmdq when a fast
        // closeAll() → cancelByOwner() arrives in the same batch.  Without
        // this final sendPendingPackets() the data that was successfully
        // submitted by the application is dropped: the cache entry is gone,
        // Phase 1 cannot dispatch a Phase 2 send, and the CONNECTION_CLOSE
        // emitted below discards the still-buffered stream data.
        // A session inherited from the parent process is the parent's, which sends this data itself (qore#10143)
        if (quic_session && !quic_session->isInherited()) {
            ngtcp2_tstamp next_expiry = 0;
            (void)sendPendingPackets(next_expiry, xsink);
            if (*xsink) {
                // Best-effort during shutdown: a send error here is fine
                // because we are about to tear the session down anyway.
                xsink->clear();
            }
        }
        // Hold socket lock for session cleanup (lock ordering: poll_mtx_ → priv->m →
        // quic_sessions_lock). Released before closeIo() which also takes
        // priv->m.
        AutoLocker al(sock->priv->m);
        // Send CONNECTION_CLOSE (RFC 9000 §10.2) so the peer sees an
        // immediate error instead of falling back to its 30s idle
        // timeout.  Without this, a graceful client disconnect leaves
        // the server's handler blocked on readQuicStreamDataBlock()
        // until its own max_idle_timeout fires — observed as
        // testH3DispatchStreamRaceOnClientClose body_read never
        // setting and testH3MultiStreamServerCrash cleanup exceeding
        // the 15s bound.  Best-effort: a send failure is fine because
        // the peer may already be gone; we still do the normal
        // teardown below.  Matches the pattern used on the server
        // side (SocketQuicServerPollOperation::abort).
        if (quic_session) {
            int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
            if (fd >= 0) {
                uint8_t close_buf[1280];
                ssize_t close_len = quic_session->writeConnectionClose(
                    close_buf, sizeof(close_buf));
                if (close_len > 0) {
                    // Client UDP socket is connect()-ed, so send()
                    // works without specifying the peer.  MSG_DONTWAIT
                    // keeps this non-blocking.
                    (void)::send(fd, close_buf,
                        static_cast<size_t>(close_len), MSG_DONTWAIT);
                }
            }
        }
        // Wake handler threads waiting for QUIC stream data/drain
        // BEFORE removing the session from the socket map; keep the
        // session registered until cleanupStreamInputStreams() finishes
        // below so a concurrent close() waits for TID release on
        // QuicSession::mtx_ instead of observing an empty map (qore#9115).
        if (quic_session) {
            session_to_cleanup = quic_session;
            session_id_to_remove = quic_session->getSessionId();
            quic_session->markClosed();
            resetSession();
        }
        qore_socket_poll_claim::releaseLocked(this);
    }
    // Release any half-read body InputStream thread assignments outside
    // the locks before removing the session from the socket map and
    // dropping our reference so callers can reclaim them immediately even
    // if another thread still holds a transient shared_ptr or races with
    // Socket::close() (qore#9115).
    if (session_to_cleanup) {
        session_to_cleanup->cleanupStreamInputStreams();
        sock->priv->socket->priv->removeQuicSession(session_id_to_remove);
        session_to_cleanup.reset();
    }
    // Close the dedicated client UDP socket to prevent fd leak.
    // Must be called outside the socket lock — closeIo() acquires it.
    sock->closeIo(xsink);
}

bool SocketQuicClientPollOperation::takeCompletedStream() {
    if (!quic_session->hasCompletedStreams()) {
        return false;
    }
    // nothing is taken if the streams of all the entries were cancelled meanwhile
    std::unique_ptr<QuicStreamInfo> stream = quic_session->takeCompletedStream();
    if (!stream) {
        return false;
    }
    cached_stream = std::move(stream);
    return true;
}

QoreHashNode* SocketQuicClientPollOperation::deliverCompletedStream(ExceptionSink* xsink) {
    assert(cached_stream);
    qcs_state = QCS::RESPONSE_READY;
    // a stream that completed before the session closed is given all the same: the next call finds the close
    if (no_io_ || quic_session->isClosed()) {
        return nullptr;
    }
    // Flush pending writes (ACKs, flow control updates, requests queued by other threads) before signaling goal
    // reached: the caller may not continue the operation at once.  An error is raised when the stream and those left
    // have been given (see continuePoll())
    ngtcp2_tstamp expiry = 0;
    sendPendingPackets(expiry, xsink);
    if (*xsink) {
        return nullptr;
    }
    // Curl pattern (curl_ngtcp2.c:928): after handle_expiry + egress,
    // re-check expiry.  If still in the past, do one more handle+flush
    // cycle to drain any timers that re-armed during the write.
    if (expiry != UINT64_MAX && expiry <= QuicSession::timestamp()) {
        sendPendingPackets(expiry, xsink);
    }
    return nullptr;
}

QoreHashNode* SocketQuicClientPollOperation::endReadingLocked(ExceptionSink* xsink) {
    assert(quic_session->isClosed());
    if (takeCompletedStream()) {
        return deliverCompletedStream(xsink);
    }
    qcs_state = QCS::CLOSED;
    qore_socket_poll_claim::releaseLocked(this);
    return nullptr;
}

void SocketQuicClientPollOperation::endWithoutIo() {
    std::lock_guard<std::mutex> poll_lock(poll_mtx_);
    no_io_ = true;
}

QoreHashNode* SocketQuicClientPollOperation::continuePoll(ExceptionSink* xsink) {
    // see poll_mtx_: abort() and migrateConnection() can be called by other threads (qore#9552)
    std::unique_lock<std::mutex> poll_lock(poll_mtx_);
    QoreHashNode* rv = continuePollLocked(xsink);
    // the streams that completed before an error are given before the error is raised, as those that completed before a
    // close are given before the close; no more I/O is done meanwhile
    if (*xsink && !xsink->isThreadExit() && quic_session
            && (qcs_state == QCS::READING || qcs_state == QCS::RESPONSE_READY)
            && (cached_stream || takeCompletedStream())) {
        qcs_state = QCS::RESPONSE_READY;
        no_io_ = true;
        {
            QoreStringDataHelper err(xsink->getExceptionErr());
            QoreStringDataHelper desc(xsink->getExceptionDesc());
            pending_err_ = err ? err.c_str() : "QUIC-POLL-ERROR";
            pending_desc_ = desc ? desc.c_str() : "the QUIC connection failed";
            pending_arg_ = xsink->getExceptionArg().refSelf();
        }
        xsink->clear();
        assert(!rv);
        return nullptr;
    }
    // the readers of datagrams and of stream data are told that the server closed the connection or that it failed, as
    // on a server; an application that uses this operation directly may keep the socket and the operation
    if ((*xsink || qcs_state == QCS::CLOSED) && quic_session && quic_session->reportCloseIfNew()) {
        std::shared_ptr<QuicSession> session = quic_session;
        // releases the registered Queues
        poll_lock.unlock();
        session->endReads();
    }
    return rv;
}

QoreHashNode* SocketQuicClientPollOperation::continuePollLocked(ExceptionSink* xsink) {
    if (no_io_) {
        if (quic_session && takeCompletedStream()) {
            return deliverCompletedStream(xsink);
        }
        cached_stream.reset();
        qcs_state = QCS::CLOSED;
        qore_socket_poll_claim::release(this);
        if (!pending_err_.empty()) {
            QoreValue arg = pending_arg_;
            pending_arg_ = QoreValue();
            xsink->raiseExceptionArg(pending_err_.c_str(), arg, "%s", pending_desc_.c_str());
            pending_err_.clear();
        }
        return nullptr;
    }

    if (qcs_state == QCS::NONE) {
        QoreHashNode* poll_info = race_addrs_.empty() ? continueResolve(xsink) : continueRace(xsink);
        // the race can be started by the resolution
        if (!*xsink && !poll_info && qcs_state == QCS::NONE && !race_addrs_.empty()) {
            poll_info = continueRace(xsink);
        }
        // the winner of a race continues with the set up of HTTP/3
        if (*xsink || poll_info || (qcs_state != QCS::HANDSHAKE_SEND && qcs_state != QCS::SETUP_HTTP3)) {
            return poll_info;
        }
    }

    AutoLocker al(sock->priv->m);

    if (!sock->priv->socket->priv->isOpen()) {
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return nullptr;
    }

    // Guard against continuePoll() after abort() has reset quic_session
    if (!quic_session) {
        xsink->raiseException("QUIC-POLL-ERROR", "QUIC client session has been aborted");
        return nullptr;
    }

    // the maximum response body size of the client can change after the session was created, and the session
    // does not keep the socket
    quic_session->setMaxResponseBodySize(
        sock->priv->socket->priv->max_response_body_size.load(std::memory_order_relaxed));
    quic_session->setMaxHeaderListSize(sock->priv->socket->priv->getMaxHeaderSize());

    // Enforce the handshake deadline if one was configured. QUIC runs over UDP,
    // so a stalled handshake gets no OS-level feedback (unlike TCP connect which
    // eventually returns ETIMEDOUT). Without this check, the outer request_timeout
    // is the only bound, producing an opaque HTTPCLIENT-TIMEOUT rather than a
    // diagnosable connect-phase error at the configured connect_timeout.
    if (handshake_deadline_ns_ > 0
        && (qcs_state == QCS::HANDSHAKE_SEND || qcs_state == QCS::HANDSHAKE_RECV)
        && QuicSession::timestamp() >= handshake_deadline_ns_) {
        qcs_state = QCS::CLOSED;
        xsink->raiseException("QUIC-HANDSHAKE-TIMEOUT",
            "QUIC handshake did not complete within the configured connect_timeout");
        return nullptr;
    }

    // Fast-fail a handshake whose peer has signalled ICMP port-unreachable
    // and not recovered within the grace window — see
    // @ref econnrefused_deadline_ns_ for the rate-limit rationale.  The
    // datagrams that arrived before this pass are read first: the handshake
    // fails only if the peer sent none (see
    // quic_client_recv_after_refusal_grace()).
    if (econnrefused_deadline_ns_ > 0
        && (qcs_state == QCS::HANDSHAKE_SEND || qcs_state == QCS::HANDSHAKE_RECV)
        && QuicSession::timestamp() >= econnrefused_deadline_ns_) {
        int rc = quic_client_recv_after_refusal_grace(*quic_session,
            qore_socket_ops(sock->priv->socket).getDescriptor(), recv_buf_, sizeof(recv_buf_), local_addr_,
            local_addrlen_, xsink);
        if (rc < 0) {
            return nullptr;
        }
        if (!rc) {
            qcs_state = QCS::CLOSED;
            xsink->raiseException("QUIC-CONNECT-REFUSED",
                "QUIC handshake target %s:%u refused datagrams (ICMP port "
                "unreachable) and did not recover within %lld ms; peer UDP port "
                "appears closed",
                qore_msg_host_text(host).c_str(), static_cast<unsigned>(port_),
                (long long)(econnrefused_grace_ns_ / 1000000LL));
            return nullptr;
        }
        // the peer answers: the datagrams read are checked in the receive
        // state, which sends nothing before it has checked them
        econnrefused_deadline_ns_ = 0;
        qcs_state = QCS::HANDSHAKE_RECV;
    }

    while (true) {
        switch (qcs_state) {
            case QCS::HANDSHAKE_SEND: {
                // Generate and send handshake packets (coalesced: timer + write)
                ngtcp2_tstamp next_expiry;
                int rv = sendPendingPackets(next_expiry, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv == SOCK_POLLOUT) {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLOUT), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                        clampPollTimeoutToDeadline(*poll_info, handshake_deadline_ns_, xsink);
                        clampPollTimeoutToDeadline(*poll_info, econnrefused_deadline_ns_, xsink);
                    }
                    return poll_info.release();
                }

                // 0-RTT: set up HTTP/3 early when 0-RTT TX key is installed
                {
                    QoreHashNode* poll_info = trySetupEarlyHttp3(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (poll_info) {
                        return poll_info;  // SOCK_POLLOUT — yield for write readiness
                    }
                }

                qcs_state = QCS::HANDSHAKE_RECV;
                [[fallthrough]];
            }

            case QCS::HANDSHAKE_RECV: {
                // Drain all available handshake datagrams
                while (true) {
#ifdef DEBUG
                    // test hook: see quic_test_inject_refusal(); the refusal arms the grace period as in
                    // recvAndProcessPacket()
                    if (quic_test_inject_refusal(test_refusal_injected_)) {
                        if (econnrefused_deadline_ns_ == 0) {
                            econnrefused_grace_ns_ = quic_econnrefused_grace_ns();
                            econnrefused_deadline_ns_ = QuicSession::timestamp() + econnrefused_grace_ns_;
                        }
                        break;
                    }
#endif
                    int rv = recvAndProcessPacket(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (rv == SOCK_POLLIN) {
                        break;  // EAGAIN — no more data
                    }
                }

                // Check if connection closed during handshake (e.g., TLS
                // rejection via CONNECTION_CLOSE).  ngtcp2_conn_read_pkt()
                // returns 0 when processing a CONNECTION_CLOSE and silently
                // enters DRAINING state — without this check the handshake
                // loop would poll forever.
                if (quic_session->isClosed()) {
                    // the peer's error tells a refused client certificate (a TLS alert) from other closes
                    // (qore#8896)
                    xsink->raiseExceptionArg("QUIC-HANDSHAKE-ERROR", quic_session->getPeerTlsAlertArg(),
                        "QUIC handshake failed: connection closed by peer: %s",
                        quic_session->describeCloseError().c_str());
                    return nullptr;
                }

                // the server was reached once the handshake has completed: recorded before HTTP/3 is set up, also
                // early for 0-RTT below, so that an error raised while it is set up is known to follow the handshake
                // (issue #5944)
                if (quic_session->isHandshakeComplete()) {
                    handshake_completed_.store(true, std::memory_order_release);
                }

                // 0-RTT: set up HTTP/3 early when 0-RTT TX key is installed
                // (may be detected after receiving server response to Initial)
                {
                    QoreHashNode* poll_info = trySetupEarlyHttp3(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (poll_info) {
                        qcs_state = QCS::HANDSHAKE_SEND;
                        return poll_info;  // SOCK_POLLOUT — yield for write readiness
                    }
                }

                // Check if handshake completed
                if (quic_session->isHandshakeComplete()) {
                    qcs_state = QCS::SETUP_HTTP3;
                } else {
                    // Send any pending handshake data (coalesced: timer + write),
                    // then yield to poll for the next round of datagrams
                    ngtcp2_tstamp next_expiry;
                    {
                        sendPendingPackets(next_expiry, xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                    }
                    qcs_state = QCS::HANDSHAKE_RECV;
                    // Compute QUIC-aware poll timeout hint so retransmission
                    // timers fire even when no packets arrive (lossy networks)
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                        clampPollTimeoutToDeadline(*poll_info, handshake_deadline_ns_, xsink);
                        clampPollTimeoutToDeadline(*poll_info, econnrefused_deadline_ns_, xsink);
                    }
                    return poll_info.release();
                }
                [[fallthrough]];
            }

            case QCS::SETUP_HTTP3: {
                // Handle 0-RTT rejection: if HTTP/3 was set up during 0-RTT but
                // early data was rejected, re-initialize with new streams
                if (quic_session->isEarlyDataRejected() && quic_session->isHttp3Ready()) {
                    quic_session->resetHttp3(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }

                // Set up HTTP/3 layer (no-op if already set up during 0-RTT)
                if (!quic_session->isHttp3Ready()) {
                    quic_session->setupHttp3(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }

                // Send any pending frames (HTTP/3 control + QPACK streams)
                // Coalesced: timer + write
                ngtcp2_tstamp setup_expiry;
                {
                    int rv = sendPendingPackets(setup_expiry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (rv == SOCK_POLLOUT) {
                        ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLOUT), xsink);
                        if (poll_info) {
                            setPollTimeoutFromExpiry(*poll_info, setup_expiry, xsink);
                        }
                        return poll_info.release();
                    }
                }

                qcs_state = QCS::READING;
                {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, setup_expiry, xsink);
                    }
                    return poll_info.release();
                }
            }

            case QCS::READING: {
                // Check for completed streams
                if (takeCompletedStream()) {
                    return deliverCompletedStream(xsink);  // goal reached
                }

                // Drain available datagrams from the socket buffer, up to
                // the per-call budget.  Each recvfrom() returns exactly one
                // UDP datagram; the budget ensures fair scheduling when
                // multiple QUIC connections share the same I/O thread.
                int packets_processed = 0;
                bool budget_exhausted = false;
                while (packets_processed < QUIC_CLIENT_RECV_BUDGET) {
                    int rv = recvAndProcessPacket(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (rv == SOCK_POLLIN) {
                        break;  // EAGAIN — no more data
                    }
                    ++packets_processed;
                    // Check for completed streams after each datagram
                    if (takeCompletedStream()) {
                        return deliverCompletedStream(xsink);  // goal reached
                    }
                }
                if (packets_processed >= QUIC_CLIENT_RECV_BUDGET) {
                    budget_exhausted = true;
                }

                // Check if connection closed
                if (quic_session->isClosed()) {
                    return endReadingLocked(xsink);
                }

                // Send any pending data (ACKs, HTTP/3 request frames, etc.)
                // Coalesced: timer + write
                {
                    ngtcp2_tstamp next_expiry;
                    int srv = sendPendingPackets(next_expiry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }

                    // sendPendingPackets runs the timer-expiry handler, which
                    // may have transitioned the session to the idle-closed
                    // state (RFC 9000 Section 10.1 silent close).  Check
                    // immediately so the UDP fd is released in the same
                    // continuePoll cycle instead of waiting another round.
                    if (quic_session->isClosed()) {
                        return endReadingLocked(xsink);
                    }

                    // Check again for completed streams
                    if (takeCompletedStream()) {
                        return deliverCompletedStream(xsink);  // goal reached
                    }

                    // After sending (e.g. HTTP/3 request frames), try a
                    // non-blocking recv before falling back to poll().  On
                    // low-latency paths (localhost, same-host), the server
                    // response may already be in the kernel socket buffer
                    // by the time sendPendingPackets() returns — this
                    // eliminates one full poll() syscall round-trip.
                    // Use remaining budget from the first recv loop.
#ifdef DEBUG
                    // a test holds the I/O thread here, after the send and before the read below, to have the peer's
                    // CONNECTION_CLOSE arrive in between (qore#9267)
                    if (qore_dbg_h3_fast_read_hold_armed.load(std::memory_order_relaxed)
                            && qore_dbg_http_hold(QoreDbgHttpHoldPoint::Http3FastRead)) {
                        // the test releases the hold once the peer sent its CONNECTION_CLOSE: wait until the
                        // datagram is readable, as its delivery on the loopback can be deferred (a hang guard
                        // bounds the wait)
                        struct pollfd pfd = {qore_socket_ops(sock->priv->socket).getDescriptor(), POLLIN, 0};
                        qore_poll_compat(&pfd, 1, 60000);
                    }
#endif
                    while (packets_processed < QUIC_CLIENT_RECV_BUDGET) {
                        int rrv = recvAndProcessPacket(xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        if (rrv == SOCK_POLLIN) {
                            break;  // EAGAIN — no more data
                        }
                        ++packets_processed;
                        if (takeCompletedStream()) {
                            return deliverCompletedStream(xsink);  // goal reached
                        }
                    }
                    if (packets_processed >= QUIC_CLIENT_RECV_BUDGET) {
                        budget_exhausted = true;
                    }

                    // the read above can process the peer's CONNECTION_CLOSE (or a stateless reset): the datagram is
                    // consumed, so no event follows it, and the operation waiting for POLLIN would see the close only
                    // when its next timer expires (qore#9267)
                    if (quic_session->isClosed()) {
                        return endReadingLocked(xsink);
                    }

#ifdef DEBUG
                    // a test holds the thread here and moves the QUIC test clock, so that the timers run by the send
                    // below close the session; only a pass of a connection with a request in flight is held, not one
                    // that a timer of the idle connection started (qore#9267)
                    if (qore_dbg_h3_pre_flush_hold_armed.load(std::memory_order_relaxed)
                            && quic_session->dbgAwaitsPeerResponse()) {
                        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Http3PreFlush);
                    }
#endif

                    // Flush any pending frames generated by the fast-path recv
                    // (e.g. MAX_STREAM_DATA for flow control).  Without this,
                    // the server may be blocked waiting for a flow-control
                    // update that sits unsent until the next continuePoll().
                    {
                        ngtcp2_tstamp fast_expiry;
                        int fast_rv = sendPendingPackets(fast_expiry, xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        // Use the tighter expiry / write requirement
                        if (fast_rv == SOCK_POLLOUT) {
                            srv = fast_rv;
                        }
                        if (fast_expiry < next_expiry) {
                            next_expiry = fast_expiry;
                        }
                    }

                    // the timers run by the send above can close the session (an idle close), as after the first
                    // send
                    if (quic_session->isClosed()) {
                        return endReadingLocked(xsink);
                    }

                    // Register for POLLIN always; add POLLOUT ONLY for a genuine
                    // socket-level partial send (SOCK_POLLOUT).  Do NOT add POLLOUT
                    // for hasPendingWrite() — UDP sockets are almost always writable,
                    // so flow-control / congestion-window-blocked data (which
                    // sendPendingPackets could not drain) would busy-loop on an
                    // always-ready POLLOUT; it is unblocked by an incoming ACK /
                    // MAX_STREAM_DATA (POLLIN) plus the PTO timer (issue #5351; see
                    // the identical guard in continuePoll()'s established-path branch).
                    int events = SOCK_POLLIN;
                    if (srv == SOCK_POLLOUT) {
                        events |= SOCK_POLLOUT;
                    }

                    // Compute QUIC-aware poll timeout hint so retransmission
                    // timers fire even when no packets arrive
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, events), xsink);
                    if (poll_info) {
                        if (budget_exhausted) {
                            // More packets may remain in the socket buffer;
                            // request immediate re-poll for fair scheduling
                            poll_info->setKeyValue("poll_timeout_ms", 0, xsink);
                        } else {
                            setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                        }
                    }
                    return poll_info.release();
                }
            }

            case QCS::RESPONSE_READY: {
                // Already reached goal; if called again, go back to reading.
                // Non-blocking mode is maintained throughout (no toggle per
                // response) — the QUIC socket always uses raw recvfrom/sendto
                //
                // Several streams can complete in one datagram: each call gives one of them as a result.  With poll
                // info here instead, a caller waited for the socket with the output stored, and the next call
                // released it.  The streams that completed before the session closed are given before the close.
                if (takeCompletedStream()) {
                    return deliverCompletedStream(xsink);  // goal reached
                }
                if (quic_session->isClosed()) {
                    return endReadingLocked(xsink);
                }
                cached_stream.reset();
                qcs_state = QCS::READING;
                continue;
            }

            case QCS::CLOSED:
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;

            default:
                xsink->raiseException("QUIC-POLL-ERROR", "invalid poll state: %d", static_cast<int>(qcs_state.load()));
                return nullptr;
        }
    }
}

int SocketQuicClientPollOperation::migrateConnection(ExceptionSink* xsink, bool* conn_id_blocked) {
    // an application thread can call it (SocketPollOperation::migrateQuicConnection()); see poll_mtx_ (qore#9552)
    std::lock_guard<std::mutex> poll_lock(poll_mtx_);
    // Create a new connected UDP socket and swap the fd on the socket object.
    // The old fd is closed immediately — this removes it from epoll so the
    // controller's next continuePoll cycle re-adds the new fd cleanly.

    if (!quic_session) {
        xsink->raiseException("QUIC-MIGRATION-ERROR", "QUIC session not initialized");
        return -1;
    }

    // a migration that must wait for the server to hold a spare connection ID of the client creates no socket;
    // QuicSession::initiateMigration() checks it again (qore#7847)
    if (!quic_session->serverHoldsSpareClientCid()) {
        if (conn_id_blocked) {
            *conn_id_blocked = true;
            return 1;
        }
        xsink->raiseException("QUIC-MIGRATION-ERROR", "the server holds no spare connection ID of the client to "
            "answer on a new path; the connection was not migrated");
        return -1;
    }

    // the descriptor is replaced below only if the socket still has this one, not only its number (qore#7003); read
    // with the generation, which getDescriptor() does not give
    uint32_t old_generation;
    int old_fd = sock->priv->socket->priv->getDescriptorGeneration(old_generation);
    if (old_fd < 0) {
        xsink->raiseException("QUIC-MIGRATION-ERROR", "socket is not open");
        return -1;
    }

    // RAII guard: auto-closes the fd on error paths; release() on success
    struct FdGuard {
        int fd;
        FdGuard(int fd) : fd(fd) {}
        ~FdGuard() { if (fd >= 0) { ::close(fd); } }
        int release() { int r = fd; fd = -1; return r; }
    };

    // Create a new UDP socket with the same address family, close-on-exec (within the close-on-exec window where the
    // system has no SOCK_CLOEXEC, qore#8844), and never on a standard descriptor number, whether a sandbox was
    // activated or not: the library creates it for the connection, which no code asked for (qore#8533, qore#8540)
    int new_fd = qore_socket_cloexec_internal(remote_addr_.ss_family, SOCK_DGRAM, 0);
    if (new_fd < 0) {
        xsink->raiseErrnoException("QUIC-MIGRATION-ERROR", errno,
            "failed to create new UDP socket for migration");
        return -1;
    }
    FdGuard fd_guard(new_fd);

    // Connect the new socket to the same remote address
    if (::connect(new_fd, reinterpret_cast<const struct sockaddr*>(&remote_addr_),
                  remote_addrlen_) < 0) {
        xsink->raiseErrnoException("QUIC-MIGRATION-ERROR", errno,
            "UDP connect() failed for migration socket");
        return -1;
    }

    // Enlarge receive buffer (same as initial socket)
    {
        int rcvbuf = 1024 * 1024;
#ifdef SO_RCVBUFFORCE
        if (setsockopt(new_fd, SOL_SOCKET, SO_RCVBUFFORCE, &rcvbuf, sizeof(rcvbuf)) < 0)
#endif
        {
            setsockopt(new_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
        }
    }

    // Get the new local address
    struct sockaddr_storage new_local;
    socklen_t new_local_len = sizeof(new_local);
    if (::getsockname(new_fd, reinterpret_cast<struct sockaddr*>(&new_local),
                      &new_local_len) < 0) {
        xsink->raiseErrnoException("QUIC-MIGRATION-ERROR", errno,
            "getsockname() failed on migration socket");
        return -1;
    }

    // Enable pktinfo (non-fatal for client sockets)
    if (enableQuicPktinfo(new_fd, new_local.ss_family) < 0) {
        printd(2, "SocketQuicClientPollOperation::migrateConnection(): enableQuicPktinfo() "
            "failed (non-fatal for client): errno=%d (%s)\n", errno, strerror(errno));
    }

    // Set non-blocking mode on the new socket
    int flags = fcntl(new_fd, F_GETFL, 0);
    if (flags < 0 || fcntl(new_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        xsink->raiseErrnoException("QUIC-MIGRATION-ERROR", errno,
            "failed to set non-blocking mode on migration socket");
        return -1;
    }

    // Initiate migration at the QUIC layer
    int rc = quic_session->initiateMigration(
        reinterpret_cast<const struct sockaddr*>(&new_local), new_local_len,
        reinterpret_cast<const struct sockaddr*>(&remote_addr_), remote_addrlen_,
        xsink, conn_id_blocked);
    if (rc) {
        // the new socket is closed by its guard; with no spare connection ID (rc == 1), nothing was changed
        return rc;
    }

    bool close_old = false;
    // Swap the fd under the socket lock to synchronize with any concurrent
    // I/O.  Since migrateConnection() is now called from the I/O thread
    // (via the migration_pending flag), there is no concurrent poll() on the
    // old fd — the epoll registration is cleanly replaced on the next cycle.
    {
        AutoLocker al(sock->priv->m);
        // the swap also bumps fd_generation so any sync I/O helper mid-wait (lock released) returns QSE_NOT_OPEN on
        // re-acquire instead of operating on the pre-migration fd; a close that raced with the migration has already
        // released the old fd, so the new fd is not installed and closed by the guard instead
        if (!sock->priv->socket->priv->replaceDescriptor(old_fd, new_fd, close_old, nullptr, nullptr,
                &old_generation)) {
            xsink->raiseException("SOCKET-CLOSED", "the socket was closed during QUIC connection migration");
            return -1;
        }
        fd_guard.release();
        memcpy(&local_addr_, &new_local, new_local_len);
        local_addrlen_ = new_local_len;
    }

    // Close old fd outside the lock — safe because the socket object now points to new_fd, and only this thread owns
    // the old one; while the controller still has it registered in its event loop, it closes it when it removes it
    // (see qore_socket_private::DescriptorHold), so its number cannot be reused for another connection before then
    if (close_old) {
        ::close(old_fd);
    }

    // Send PATH_CHALLENGE + pending request frames immediately so the server
    // learns the new source address before the next poll() cycle
    {
        ngtcp2_tstamp expiry;
        sendPendingPackets(expiry, xsink);
        if (*xsink) {
            xsink->handleExceptions();
        }
    }

    printd(2, "SocketQuicClientPollOperation::migrateConnection(): migrated fd %d -> %d "
        "(session %lld)\n", old_fd, new_fd,
        (long long)quic_session->getSessionId());

    return 0;
}

// ============================================================
// SocketQuicServerPollOperation
// ============================================================

SocketQuicServerPollOperation::SocketQuicServerPollOperation(
    ExceptionSink* xsink, QoreSocketObject* sock)
    : SocketPollSocketOperationBase(sock) {
    AutoLocker al(sock->priv->m);

    // Validate socket
    if (sock->priv->checkOpen(xsink)) {
        return;
    }
    if (sock->priv->socket->priv->stype != SOCK_DGRAM) {
        xsink->raiseException("QUIC-ERROR", "QUIC requires a UDP (SOCK_DGRAM) socket; this socket has type %d",
            sock->priv->socket->priv->stype);
        return;
    }

    // Set non-blocking guard flag on QoreSocketObject
    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Set OS-level non-blocking mode on the fd — required because QUIC uses
    // raw recvfrom()/sendto() on the UDP socket
    if (sock->priv->socket->priv->set_non_blocking(true, xsink)) {
        qore_socket_poll_claim::releaseLocked(this);
        return;
    }

    // Cache local address (family + port); per-packet destination IP is
    // extracted from pktinfo control messages in recvAndProcessPacket()
    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();

    // Enlarge UDP receive buffer to prevent packet drops under burst traffic.
    // QUIC servers may receive bursts of client traffic (handshake retries,
    // multiplexed requests); 1MB matches common QUIC implementation defaults.
    {
        int rcvbuf = 1024 * 1024;
#ifdef SO_RCVBUFFORCE
        if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &rcvbuf, sizeof(rcvbuf)) < 0)
#endif
        {
            setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
        }
    }

    local_addrlen_ = sizeof(local_addr_);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local_addr_), &local_addrlen_) < 0) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "getsockname() failed on QUIC server socket");
        return;
    }
    if (enableQuicPktinfo(fd, local_addr_.ss_family) < 0) {
        printd(0, "SocketQuicServerPollOperation: enableQuicPktinfo() failed: errno=%d (%s)\n",
            errno, strerror(errno));
    }

    // the dispatcher of the socket is created here, where an error can be reported, and not when the first datagram
    // arrives (qore#7750)
    if (!sock->priv->socket->priv->getQuicDispatcher(xsink)) {
        return;
    }

    // Copy sessions from qore_socket_private (from previous poll ops).
    // This is a snapshot: new sessions are added to both sessions_ and the
    // authoritative map; stale entries in sessions_ are harmless because
    // shared_ptr prevents use-after-free and session IDs are never reused.
    {
        AutoLocker al2(sock->priv->socket->priv->quic_sessions_lock);
        sessions_ = sock->priv->socket->priv->quic_sessions;
    }

    // Start by waiting for QUIC packets
    qcs_state = sessions_.empty() ? QCS::HANDSHAKE_RECV : QCS::READING;
}

const char* SocketQuicServerPollOperation::getStateImpl() const {
    switch (qcs_state) {
        case QCS::NONE: return "initializing";
        case QCS::HANDSHAKE_RECV: return "handshake-recv";
        case QCS::READING: return "reading";
        case QCS::REQUEST_READY: return "request-ready";
        case QCS::HEADERS_READY: return "headers-ready";
        default: return "unknown";
    }
}

void SocketQuicServerPollOperation::setHeadersOnly(bool v) {
    headers_only_ = v;
    for (auto& [id, session] : sessions_) {
        session->setHeadersOnlyMode(v);
    }
}

void SocketQuicServerPollOperation::setMaxRequestBodySize(int64_t size) {
    max_request_body_size_ = size;
    for (auto& [id, session] : sessions_) {
        session->setMaxRequestBodySize(size);
    }
}

void SocketQuicServerPollOperation::setInputStreamSendBoundDefault(int64_t min_rate, int64_t window_ms,
        int64_t stall_ms) {
    send_bound_set_ = true;
    send_bound_min_rate_ = min_rate;
    send_bound_window_ms_ = window_ms;
    send_bound_stall_ms_ = stall_ms;
    for (auto& [id, session] : sessions_) {
        session->setInputStreamSendBound(min_rate, window_ms, stall_ms, true);
    }
}

void SocketQuicServerPollOperation::setConnectionLimit(std::shared_ptr<HttpConnectionLimit> limit) {
    AutoLocker al(sock->priv->m);
    connection_limit_ = std::move(limit);
}

#ifdef DEBUG
// see qore_quic_test_max_server_sessions()
static std::atomic<size_t> quic_test_max_server_sessions{0};

void qore_quic_test_max_server_sessions(size_t max) {
    quic_test_max_server_sessions.store(max, std::memory_order_release);
}
#endif

size_t SocketQuicServerPollOperation::getMaxSessions() const {
#ifdef DEBUG
    if (size_t max = quic_test_max_server_sessions.load(std::memory_order_acquire)) {
        return max;
    }
#endif
    // a listener with a higher limit of connections needs a session for each of them
    return connection_limit_ ? std::max(MAX_QUIC_SERVER_SESSIONS,
        static_cast<size_t>(connection_limit_->getEffectiveQuicMaxConnections())) : MAX_QUIC_SERVER_SESSIONS;
}

void SocketQuicServerPollOperation::logConnectionRefused(const char* what, int64_t max, const char* action) {
    HttpConnectionLimit::RefusalLogDecision decision{true, 0};
    if (connection_limit_) {
        decision = connection_limit_->recordRefusal(q_clock_getmicros_monotonic());
    }
    if (!decision.should_log) {
        return;
    }
    if (decision.suppressed > 0) {
        qore_async_io_log(QORE_LOG_LEVEL_WARN,
            "QUIC: max %s (%lld) reached, %s (%lld additional refusal(s) suppressed)", what, (long long)max, action,
            (long long)decision.suppressed);
    } else {
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: max %s (%lld) reached, %s", what, (long long)max, action);
    }
}

bool SocketQuicServerPollOperation::acquireConnectionSlot(QuicSession& session) {
    if (!connection_limit_ || session.hasConnectionSlot()) {
        return true;
    }
    HttpConnectionSlot slot = connection_limit_->tryAcquireQuic();
    if (slot) {
        // a session that another thread closed meanwhile takes no slot: it is given back here
        session.setConnectionSlot(std::move(slot));
        return true;
    }
    logConnectionRefused("connections", connection_limit_->getEffectiveQuicMaxConnections(),
        "refusing a new connection");
    // the client is told at once: a dropped packet would let it wait for its timeout
    uint8_t close_buf[1280];
    session.setConnectionRefused();
    ssize_t close_len = session.writeConnectionClose(close_buf, sizeof(close_buf));
    if (close_len > 0) {
        struct sockaddr_storage remote_addr;
        socklen_t remote_addrlen;
        session.getRemoteAddrCopy(remote_addr, remote_addrlen);
        (void)sendto(qore_socket_ops(sock->priv->socket).getDescriptor(), close_buf, static_cast<size_t>(close_len), 0,
            reinterpret_cast<const struct sockaddr*>(&remote_addr), remote_addrlen);
    }
    // removed with the other closed sessions; see cleanupClosedSessions()
    session.markClosed();
    return false;
}

QoreHashNode* SocketQuicServerPollOperation::checkHeadersOnlyDispatch(bool& handled,
        ExceptionSink* xsink) {
    handled = false;
    if (!headers_only_) {
        return nullptr;
    }
    // Iterate sessions to find one with a headers-ready stream
    for (auto& [id, session] : sessions_) {
        auto stream = session->takeHeadersReadyStreamCopy();
        if (stream) {
            handled = true;
            cached_stream_ = std::make_unique<CachedStream>();
            cached_stream_->session_id = session->getSessionId();
            cached_stream_->stream = std::move(stream);
            cached_stream_->session = session;
            qcs_state = QCS::HEADERS_READY;
            qore_socket_poll_claim::releaseLocked(this);
            return nullptr;  // goal reached
        }
    }
    return nullptr;
}

QoreValue SocketQuicServerPollOperation::getOutput() const {
    if (!cached_stream_) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    h->setKeyValue("session_id", cached_stream_->session_id, nullptr);
    h->setKeyValue("method", new QoreStringNode(cached_stream_->stream->method), nullptr);
    h->setKeyValue("path", new QoreStringNode(cached_stream_->stream->path), nullptr);
    h->setKeyValue("stream_id", cached_stream_->stream->stream_id, nullptr);

    if (!cached_stream_->stream->error_message.empty()) {
        h->setKeyValue("err", new QoreStringNode(cached_stream_->stream->header_too_large ? "HTTP-HEADER-TOO-LARGE"
            : "QUIC-BODY-TOO-LARGE"), nullptr);
        h->setKeyValue("desc", new QoreStringNode(cached_stream_->stream->error_message), nullptr);
    }

    if (!cached_stream_->stream->authority.empty()) {
        h->setKeyValue("authority", new QoreStringNode(cached_stream_->stream->authority), nullptr);
    }
    if (!cached_stream_->stream->scheme.empty()) {
        h->setKeyValue("scheme", new QoreStringNode(cached_stream_->stream->scheme), nullptr);
    }

    // Extract peer address from the session that owns this stream
    if (cached_stream_->session) {
        struct sockaddr_storage raddr;
        socklen_t raddr_len;
        cached_stream_->session->getRemoteAddrCopy(raddr, raddr_len);
        char addr_buf[INET6_ADDRSTRLEN];
        int peer_port = 0;
        if (raddr.ss_family == AF_INET) {
            const auto* sin = reinterpret_cast<const struct sockaddr_in*>(&raddr);
            inet_ntop(AF_INET, &sin->sin_addr, addr_buf, sizeof(addr_buf));
            peer_port = ntohs(sin->sin_port);
        } else if (raddr.ss_family == AF_INET6) {
            const auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(&raddr);
            inet_ntop(AF_INET6, &sin6->sin6_addr, addr_buf, sizeof(addr_buf));
            peer_port = ntohs(sin6->sin6_port);
        } else {
            snprintf(addr_buf, sizeof(addr_buf), "unknown");
        }
        h->setKeyValue("peer_address", new QoreStringNode(addr_buf), nullptr);
        h->setKeyValue("peer_port", peer_port, nullptr);
    }

    // RFC 9220: Add :protocol pseudo-header for extended CONNECT
    if (!cached_stream_->stream->connect_protocol.empty()) {
        h->setKeyValue("connect_protocol", new QoreStringNode(cached_stream_->stream->connect_protocol), nullptr);
    }

    // Headers
    // RFC 9114 section 4.2.1: multiple header values must be concatenated for
    // compatibility with HTTP/1.1 processing code.  Cookie uses "; " (RFC 9114
    // section 4.2.1), other headers use ", " (RFC 7230 section 3.2.6).
    // set-cookie is an exception and must remain as a list (RFC 7230 section 3.2.2).
    ReferenceHolder<QoreHashNode> headers(new QoreHashNode(autoTypeInfo), nullptr);
    for (const auto& hdr : cached_stream_->stream->headers) {
        if (hdr.second.size() == 1) {
            headers->setKeyValue(hdr.first.c_str(), qore_http_field_value_string(hdr.second[0].data(),
                hdr.second[0].size()), nullptr);
        } else if (hdr.first == "cookie") {
            // RFC 9114 section 4.2.1: concatenate cookie values with "; "
            QoreStringNode* combined = new QoreStringNode;
            for (size_t i = 0; i < hdr.second.size(); ++i) {
                if (i > 0) {
                    combined->concat("; ");
                }
                combined->concat(hdr.second[i]);
            }
            qore_http_field_value_check(combined);
            headers->setKeyValue("cookie", combined, nullptr);
        } else if (hdr.first == "set-cookie") {
            // set-cookie must not be combined (RFC 7230 section 3.2.2)
            ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), nullptr);
            for (const auto& v : hdr.second) {
                values->push(qore_http_field_value_string(v.data(), v.size()), nullptr);
            }
            headers->setKeyValue("set-cookie", values.release(), nullptr);
        } else {
            // RFC 7230 section 3.2.6: concatenate with ", "
            QoreStringNode* combined = new QoreStringNode;
            for (size_t i = 0; i < hdr.second.size(); ++i) {
                if (i > 0) {
                    combined->concat(", ");
                }
                combined->concat(hdr.second[i]);
            }
            qore_http_field_value_check(combined);
            headers->setKeyValue(hdr.first.c_str(), combined, nullptr);
        }
    }
    // RFC 9220: Add :protocol to headers hash (parallel to HTTP/2 for handler compatibility)
    if (!cached_stream_->stream->connect_protocol.empty()) {
        // obs-text is given in ISO-8859-1 (qore#6554)
        const std::string& proto = cached_stream_->stream->connect_protocol;
        headers->setKeyValue(":protocol", qore_http_field_value_string(proto.data(), proto.size()), nullptr);
    }
    h->setKeyValue("headers", headers.release(), nullptr);

    // Body
    if (!cached_stream_->stream->body.empty()) {
        SimpleRefHolder<BinaryNode> body(new BinaryNode());
        body->append(cached_stream_->stream->body.data(), cached_stream_->stream->body.size());
        h->setKeyValue("body", body.release(), nullptr);
    }

    // Indicate headers-only dispatch (stream still in map for incremental reading)
    if (qcs_state == QCS::HEADERS_READY) {
        h->setKeyValue("hdr", true, nullptr);
        h->setKeyValue("headers_end_stream", cached_stream_->stream->headers_end_stream, nullptr);
    }

    // Consume the cached stream so subsequent calls return NOTHING
    cached_stream_.reset();

    return h.release();
}

#ifdef DEBUG
// see qore_quic_test_hold_server_output()
static std::atomic<bool> quic_test_hold_server_output_flag{false};

void qore_quic_test_hold_server_output(bool hold) {
    quic_test_hold_server_output_flag.store(hold, std::memory_order_release);
}
#endif

int SocketQuicServerPollOperation::processTimersAndSendAll(
    ngtcp2_tstamp& min_expiry, ExceptionSink* xsink) {
    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    min_expiry = UINT64_MAX;
#ifdef DEBUG
    // a test closes the connections before the I/O thread has sent what waits
    if (quic_test_hold_server_output_flag.load(std::memory_order_acquire)) {
        return 0;
    }
#endif
    int result = 0;

    // an error of one session ends that session only: raised to the caller, it would end the listener's operation, and
    // so every connection of the listener
    ExceptionSink session_xsink;
    for (auto& entry : sessions_) {
        auto& session = entry.second;
        if (session->isClosed()) {
            // Clear stale pending_write flag to prevent POLLOUT spin.
            // A closed session won't generate any more packets, but
            // pending_write_ may still be set from the last successful
            // ngtcp2_conn_read_pkt() call before the session closed.
            // Without this, hasPendingWrite() returns true, events include
            // POLLOUT, and UDP (always writable) causes a busy-loop.
            session->clearPendingWrite();
            continue;
        }

        // Coalesced: timer check + packet generation + next expiry (1 lock per session); the datagrams that earlier
        // sends of the session did not send come first (qore#7414)
        pkt_batch_.clear();
        auto tw = session->processTimerAndWrite(pkt_batch_, &session_xsink);
#ifdef DEBUG
        {
            struct sockaddr_storage test_addr;
            socklen_t test_addrlen;
            session->getRemoteAddrCopy(test_addr, test_addrlen);
            if (qore_quic_test_session_error(reinterpret_cast<const struct sockaddr*>(&test_addr))) {
                session_xsink.raiseException("QUIC-TEST-ERROR", "the error of a test");
                tw.error = true;
            }
        }
#endif
        if (tw.error || session_xsink) {
            {
                QoreStringValueHelper err_str(session_xsink.getExceptionErr());
                QoreStringValueHelper desc_str(session_xsink.getExceptionDesc());
                endFailedSession(fd, *session, *err_str ? err_str->c_str() : "unknown",
                    *desc_str ? desc_str->c_str() : "unknown");
            }
            session_xsink.clear();
            // the next pass, which reports the close, is made at once
            min_expiry = 0;
            continue;
        }
        if (tw.next_expiry < min_expiry) {
            min_expiry = tw.next_expiry;
        }

        if (pkt_batch_.empty()) {
            continue;
        }

        // Send QUIC packets as UDP datagrams to the session's remote address.
        // Copy the address under the session lock to avoid reading a partially-
        // updated address if migration changes it concurrently.
        struct sockaddr_storage peer_addr;
        socklen_t peer_addrlen;
        session->getRemoteAddrCopy(peer_addr, peer_addrlen);

        // Copy per-session local address for source IP pinning (multi-homed servers)
        struct sockaddr_storage local_addr;
        socklen_t local_addrlen;
        session->getLocalAddrCopy(local_addr, local_addrlen);

        // the datagrams not sent are kept by the session for its next write: all sessions share the socket, and
        // each keeps its own, so that none is dropped by another session's write (qore#7414)
        [[maybe_unused]] int count = pkt_batch_.size();
        QuicSendResult rc = session->sendPackets(fd, pkt_batch_,
            reinterpret_cast<const struct sockaddr*>(&peer_addr), peer_addrlen,
            reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen);
        printd(5, "processTimersAndSendAll() session %lld: %d packets, result %d\n", (long long)entry.first, count,
            static_cast<int>(rc));
        switch (rc) {
            case QuicSendResult::Sent:
                break;
            case QuicSendResult::WaitWritable:
                printd(1, "SocketQuicServerPollOperation::processTimersAndSendAll(): QUIC send blocked for session "
                    "%lld (%d packets)\n", (long long)entry.first, count);
                result = SOCK_POLLOUT;
                break;
            case QuicSendResult::Backoff: {
                // no event reports when the datagrams can be sent: the operation is woken at the time to send them
                // again
                ngtcp2_tstamp retry_at = session->getSendRetryAt();
                if (retry_at < min_expiry) {
                    min_expiry = retry_at;
                }
                if (session->noteSendError(ENOBUFS, false)) {
                    endFailedSession(fd, *session, "QUIC-SEND-ERROR",
                        "nothing could be sent to the client for the idle timeout of the connection");
                    // the next pass, which reports the close, is made at once
                    min_expiry = 0;
                }
                break;
            }
            case QuicSendResult::Error: {
                int err = errno;
                // only an error of the socket itself, which all sessions share, ends the operation
                if (isQuicSocketError(err)) {
                    xsink->raiseErrnoException("QUIC-SEND-ERROR", err, "sendto/sendmmsg() failed");
                    return -1;
                }
                if (session->noteSendError(err, true)) {
                    endFailedSession(fd, *session, "QUIC-SEND-ERROR",
                        "nothing could be sent to the client for the idle timeout of the connection");
                    // the next pass, which reports the close, is made at once
                    min_expiry = 0;
                }
                break;
            }
        }
    }

    return result;
}

void SocketQuicServerPollOperation::sendQueuedFrames(int fd, QuicSession& session) {
    // a connection that has ended sends nothing more
    if (session.isClosed()) {
        return;
    }
    try {
        QuicPacketBatch packets;
        session.writeQueuedFrames(packets);
        if (packets.empty()) {
            return;
        }
        struct sockaddr_storage peer_addr;
        socklen_t peer_addrlen;
        session.getRemoteAddrCopy(peer_addr, peer_addrlen);
        struct sockaddr_storage local_addr;
        socklen_t local_addrlen;
        session.getLocalAddrCopy(local_addr, local_addrlen);
        // not with QuicSession::sendPackets(): that is for the I/O thread, which can send for the session at the same
        // time, and what the socket does not take now is not sent later
        QuicSendBackoff backoff;
        (void)sendQuicPacketsKeepingUnsent(fd, packets, backoff, QuicSession::timestamp(),
            reinterpret_cast<const struct sockaddr*>(&peer_addr), peer_addrlen,
            reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen);
    } catch (const std::bad_alloc&) {
        // the client is only told of the close
    }
}

void SocketQuicServerPollOperation::endFailedSession(int fd, QuicSession& session, const char* err,
        const char* desc) {
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: closing session %lld after an error: %s: %s",
        (long long)session.getSessionId(), err, desc);
    // the client is told, if the connection can still write; best effort, as the peer may be gone
    uint8_t close_buf[1280];
    ssize_t close_len = session.writeConnectionClose(close_buf, sizeof(close_buf));
    if (close_len > 0 && fd >= 0) {
        struct sockaddr_storage remote_addr;
        socklen_t remote_addrlen;
        session.getRemoteAddrCopy(remote_addr, remote_addrlen);
        (void)sendto(fd, close_buf, static_cast<size_t>(close_len), 0,
            reinterpret_cast<const struct sockaddr*>(&remote_addr), remote_addrlen);
    }
    // its waiting readers and writers are woken; the next pass reports the close, and the session is reaped later
    session.endFailed();
}

int SocketQuicServerPollOperation::recvAndProcessPacket(ExceptionSink* xsink, QuicSession** target_out) {
    // Per-thread heap scratch to reduce stack pressure (see QuicCommon.h for rationale); not static
    // thread_local objects, which would take their size from the stack of every thread (see QoreThreadScratch)
    struct ServerRecvScratch {
        struct sockaddr_storage src_addr;
        alignas(alignof(struct cmsghdr)) uint8_t cmsg_buf[QUIC_CMSG_BUF_SIZE];
    };
    QoreThreadScratch<ServerRecvScratch> scratch;
    if (!scratch) {
        xsink->raiseErrnoException("QUIC-RECV-ERROR", ENOMEM, "cannot allocate the receive buffers of this thread");
        return -1;
    }
    auto& src_addr = scratch->src_addr;
    auto& cmsg_buf = scratch->cmsg_buf;
    socklen_t src_addrlen = sizeof(src_addr);

    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    size_t cmsg_len = sizeof(cmsg_buf);
#ifdef DEBUG
    qore_quic_test_note_receive_fd(fd);
    int test_error = qore_quic_test_receive_error(fd);
#else
    constexpr int test_error = 0;
#endif
    ssize_t nread;
    if (test_error) {
        nread = -1;
        errno = test_error;
    } else {
        nread = recvQuicPacket(fd, recv_buf_, sizeof(recv_buf_), 0,
                                    reinterpret_cast<struct sockaddr*>(&src_addr), &src_addrlen,
                                    cmsg_buf, &cmsg_len);
    }
    if (nread < 0) {
        int err = errno;
        if (err == EAGAIN || err == EWOULDBLOCK) {
            recv_errors_ = 0;
            return SOCK_POLLIN;  // no data available
        }
        if (err == EMSGSIZE) {
            return 0;  // truncated datagram discarded; continue draining
        }
        // the system can report here that an earlier datagram to one client could not be delivered, or a shortage:
        // reading takes the error, and the next datagram can be received.  An error that stays is the socket's
        if (!isQuicSocketError(err) && ++recv_errors_ <= MAX_RECV_ERRORS) {
            printd(1, "SocketQuicServerPollOperation::recvAndProcessPacket(): recvmsg() failed: %d\n", err);
            return 0;
        }
        recv_errors_ = 0;
        xsink->raiseErrnoException("QUIC-RECV-ERROR", err, "recvmsg() failed");
        return -1;
    }
    recv_errors_ = 0;

    if (nread == 0) {
        return 0;
    }

    // Start from cached local address (has correct family + port), then
    // overwrite the IP from pktinfo for actual per-packet destination
    struct sockaddr_storage local_addr;
    socklen_t local_addrlen = local_addrlen_;
    memcpy(&local_addr, &local_addr_, local_addrlen_);
    extractPktinfoAddr(cmsg_buf, cmsg_len, local_addr_.ss_family, &local_addr);

    // Try to dispatch via DCID to an existing session.  The dispatcher returns a
    // session ID, which must be pinned through the owning map: a session that was
    // reaped (cleanupClosedSessions()) or aborted while another thread still held
    // a transient shared_ptr can leave stale CID entries behind, and its
    // destruction may be pending on that other thread — the map miss below is
    // what makes such late packets safe to drop.
    // the constructor created the dispatcher, so this call does not fail
    QoreDatagramDispatcher* dp = sock->priv->socket->priv->getQuicDispatcher(xsink);
    if (!dp) {
        return -1;
    }
    QoreDatagramDispatcher& dispatcher = *dp;
    int64_t target_sid = dispatcher.dispatch(recv_buf_, static_cast<size_t>(nread));

    // Pin the target session for the whole packet-processing call
    std::shared_ptr<QuicSession> pinned;
    QuicSession* target_session = nullptr;
    // header of the Initial that created a new session, and whether that Initial returned a valid Retry
    // token; used to answer an NGTCP2_ERR_RETRY with a Retry packet (see QuicSession::dropped_)
    ngtcp2_pkt_hd new_hdr;
    bool new_session_created = false;
    bool new_session_validated = false;
    // the static key of the listener's stateless resets is derived before its first connection, whose tokens are
    // derived from it, and before a packet of a connection that it does not know is answered (qore#6931)
    if (sock->priv->pk) {
        dispatcher.ensureStatelessResetKey(sock->priv->pk);
    }
    // a packet of a connection that the listener does not know (a removed connection, or one of a server before a
    // restart) is answered with a stateless reset, which ends the client's connection at once (qore#6931)
    auto send_reset = [&]() {
        quic_send_stateless_reset(fd, dispatcher, recv_buf_, static_cast<size_t>(nread),
            reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen,
            reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen);
    };
    if (target_sid >= 0) {
        auto sit = sessions_.find(target_sid);
        if (sit == sessions_.end()) {
            // Stale CID for a removed session — drop the packet
            send_reset();
            return 0;
        }
        pinned = sit->second;
        target_session = pinned.get();
    } else {
        // Unknown DCID — check if this is an Initial packet for a new connection
        ngtcp2_pkt_hd hdr;
        int rv = ngtcp2_accept(&hdr, recv_buf_, static_cast<size_t>(nread));
        if (rv != 0) {
            // Not a valid Initial packet: a short-header packet of a connection that the listener does not know
            send_reset();
            return 0;
        }

        if (!sock->priv->cert || !sock->priv->pk) {
            xsink->raiseException("QUIC-ERROR",
                "server certificate and private key must be set on the socket "
                "before accepting QUIC connections");
            return -1;
        }

        // a draining server takes no new connection; the client's handshake fails when the listener closes
        // (qore#5899)
        if (sock->priv->http_draining.load(std::memory_order_acquire)) {
            return 0;
        }

        // the number of sessions in memory is limited before one is allocated, whatever their state (qore#10346)
        if (sessions_.size() >= getMaxSessions()) {
            logConnectionRefused("sessions", static_cast<int64_t>(getMaxSessions()), "dropping a new connection");
            return 0;
        }

        // Get or create the shared server SSL_CTX for session ticket key continuity (0-RTT)
        SSL_CTX* shared_ctx = sock->priv->socket->priv->getOrCreateQuicServerSslCtx(
            sock->priv->cert, sock->priv->pk, xsink);
        if (*xsink) {
            QoreStringValueHelper err_str(xsink->getExceptionErr());
            QoreStringValueHelper desc_str(xsink->getExceptionDesc());
            qore_async_io_log(QORE_LOG_LEVEL_WARN,
                "QUIC: failed to create shared server SSL_CTX: %s: %s",
                *err_str ? err_str->c_str() : "unknown",
                *desc_str ? desc_str->c_str() : "unknown");
            xsink->clear();
            return 0;
        }

        // A client that returns a Retry token this process issued has a validated address; its
        // session is created with the original DCID recorded in the token.  An unverifiable token
        // (expired, from another process, or forged) is ignored: the Initial is treated as a new
        // connection without address validation.
        ngtcp2_cid retry_odcid;
        bool retry_validated = hdr.tokenlen && QuicSession::verifyRetryToken(hdr,
            reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen, retry_odcid);

        // Create a new session with dispatcher for CID registration and shared SSL_CTX.
        // Pass through the socket's ssl_verify_mode to enable mTLS when configured.
        auto new_session = QuicSession::createServer(
            sock->priv->socket->priv, xsink, &hdr,
            sock->priv->cert, sock->priv->pk,
            reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen,
            reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen,
            &dispatcher, shared_ctx,
            sock->priv->socket->priv->ssl_verify_mode,
            sock->priv->socket->priv->ssl_accept_all_certs,
            retry_validated ? &retry_odcid : nullptr);
        if (*xsink || !new_session) {
            // Log and continue — a single client's failed handshake should not
            // abort the server for all other clients
            QoreStringValueHelper err_str(xsink->getExceptionErr());
            QoreStringValueHelper desc_str(xsink->getExceptionDesc());
            qore_async_io_log(QORE_LOG_LEVEL_WARN,
                "QUIC: failed to create server session: %s: %s",
                *err_str ? err_str->c_str() : "unknown",
                *desc_str ? desc_str->c_str() : "unknown");
            xsink->clear();
            return 0;
        }

        // Store in both local and qore_socket_private session maps
        sessions_[new_session->getSessionId()] = new_session;
        sock->priv->socket->priv->addQuicSession(new_session);
        // Propagate headers-only mode to new sessions
        if (headers_only_) {
            new_session->setHeadersOnlyMode(true);
        }
        // Propagate max request body size to new sessions
        if (max_request_body_size_ > 0) {
            new_session->setMaxRequestBodySize(max_request_body_size_);
        }
        // the listener's default bounds of the response bodies (qore#7653)
        if (send_bound_set_) {
            new_session->setInputStreamSendBound(send_bound_min_rate_, send_bound_window_ms_, send_bound_stall_ms_,
                true);
        }

        target_session = new_session.get();
        // keep the new session pinned for this call: a dropped session is removed from the maps below
        pinned = new_session;
        new_hdr = hdr;
        new_session_created = true;
        new_session_validated = retry_validated;
    }

    // Return the target session to the caller for targeted stream checking
    if (target_out) {
        *target_out = target_session;
    }

    // Build path for ngtcp2
    // ngtcp2_conn_read_pkt copies the path addresses; stack-local is safe
    ngtcp2_path path;
    path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&local_addr);
    path.local.addrlen = local_addrlen;
    path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&src_addr);
    path.remote.addrlen = src_addrlen;

    target_session->readPacket(recv_buf_, static_cast<size_t>(nread), path, xsink);
    if (*xsink && target_session->isDropped()) {
        // The client's first Initial datagram was lost or reordered (see QuicSession::dropped_):
        // drop the session silently — no CONNECTION_CLOSE, which the client would take as a failed
        // handshake — and unregister its CIDs now, so the client's retransmitted Initial, which
        // carries the same DCID, is accepted as a new connection instead of being routed here.
        printd(1, "SocketQuicServerPollOperation::recvAndProcessPacket(): dropping session %lld: %s\n",
            (long long)target_session->getSessionId(), "first client Initial does not start the ClientHello");
        xsink->clear();
#ifdef DEBUG
        // a client that returned a valid Retry token is buffered, not dropped (see dbg_quic_server_retry_counts())
        if (new_session_validated) {
            qore_dbg_quic_server_validated_drops.fetch_add(1, std::memory_order_relaxed);
        }
#endif
        int64_t sid = target_session->getSessionId();
        target_session->unregisterFromDispatcher();
        sock->priv->socket->priv->removeQuicSession(sid);
        sessions_.erase(sid);
        // ngtcp2 asks for a Retry when the second part of the ClientHello arrived first: the Retry
        // validates the client's address, so the client's next Initial is accepted even if its first
        // datagram is lost again; without one, both datagrams must arrive in the same PTO round.
        // Never answer an Initial that already returned a valid token: the client does not
        // accept a second Retry (RFC 9000 section 17.2.5.2).
        if (new_session_created && !new_session_validated && target_session->isRetryRequested()) {
            uint8_t retry_buf[NGTCP2_MAX_UDP_PAYLOAD_SIZE];
            ssize_t retry_len = QuicSession::writeRetry(retry_buf, sizeof(retry_buf), new_hdr,
                reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen);
            if (retry_len > 0) {
                int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
                ssize_t sent = sendto(fd, retry_buf, static_cast<size_t>(retry_len), 0,
                    reinterpret_cast<const struct sockaddr*>(&src_addr), src_addrlen);
#ifdef DEBUG
                // see dbg_quic_server_retry_counts()
                if (sent > 0) {
                    qore_dbg_quic_server_retries_sent.fetch_add(1, std::memory_order_relaxed);
                }
#else
                (void)sent;
#endif
            }
        }
        if (target_out) {
            *target_out = nullptr;
        }
        return 0;
    }
    if (*xsink) {
        // A single session's packet read failure (e.g., TLS handshake error when
        // client cert is required but not provided) should not abort the entire
        // server listener.  Log the error and send a CONNECTION_CLOSE to the
        // client so it gets a clean error instead of timing out.
        QoreStringValueHelper err_str(xsink->getExceptionErr());
        QoreStringValueHelper desc_str(xsink->getExceptionDesc());
        qore_async_io_log(QORE_LOG_LEVEL_WARN,
            "QUIC: readPacket() failed for session %lld: %s: %s",
            (long long)target_session->getSessionId(),
            *err_str ? err_str->c_str() : "unknown",
            *desc_str ? desc_str->c_str() : "unknown");
        xsink->clear();

        // Send CONNECTION_CLOSE frame so the client gets an immediate error
        // rather than waiting for a timeout.  The ngtcp2 connection has the
        // TLS alert set from the failed SSL_do_handshake().
        {
            uint8_t close_buf[1280];  // minimum QUIC packet size
            ssize_t close_len = target_session->writeConnectionClose(
                close_buf, sizeof(close_buf));
            if (close_len > 0) {
                struct sockaddr_storage remote_addr;
                socklen_t remote_addrlen;
                target_session->getRemoteAddrCopy(remote_addr, remote_addrlen);
                int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
                (void)sendto(fd, close_buf, static_cast<size_t>(close_len), 0,
                    reinterpret_cast<const struct sockaddr*>(&remote_addr),
                    remote_addrlen);
            }
        }

        // Clear target_out so the caller does not use this failed session
        if (target_session->isClosed()) {
            target_session->releaseConnectionSlot();
        }
        if (target_out) {
            *target_out = nullptr;
        }
        return 0;
    }

    // If the packet closed the session (e.g. peer CONNECTION_CLOSE or stateless reset), release its
    // connection limit slot immediately rather than waiting for periodic session reaping
    if (target_session->isClosed()) {
        target_session->releaseConnectionSlot();
    }

    // If handshake just completed and HTTP/3 not yet set up, do it now; a closed session (a refused one that waits for
    // its removal, for example) takes no slot anymore, whatever its client still sends
    if (target_session->isHandshakeComplete() && !target_session->isHttp3Ready()
            && !target_session->isMarkedClosed() && !target_session->isClosed()) {
        // the connection counts for the listener's limit of TCP and QUIC connections from here on (qore#10346)
        if (!acquireConnectionSlot(*target_session)) {
            if (target_out) {
                *target_out = nullptr;
            }
            return 0;
        }
        target_session->setupHttp3(xsink);
        if (*xsink) {
            // Log and continue — a single session's HTTP/3 setup failure should not
            // halt the server for all other clients
            QoreStringValueHelper err_str(xsink->getExceptionErr());
            QoreStringValueHelper desc_str(xsink->getExceptionDesc());
            qore_async_io_log(QORE_LOG_LEVEL_WARN,
                "QUIC: setupHttp3() failed for session %lld: %s: %s",
                (long long)target_session->getSessionId(),
                *err_str ? err_str->c_str() : "unknown",
                *desc_str ? desc_str->c_str() : "unknown");
            xsink->clear();
        }
    }

    return 0;
}

// Remove sessions that are closed and have no pending completed streams.
// This also removes CIDs from the dispatcher — explicitly, via
// unregisterFromDispatcher(), NOT by relying on ~QuicSession(): the destructor
// runs on whatever thread drops the last shared_ptr, and a foreign thread's
// transient reference can keep the session alive past this reap, which would
// leave its CIDs routable to a removed session in the meantime.
// Called periodically from continuePoll() to avoid unbounded session growth.
// Note: idle sessions are handled by ngtcp2's built-in idle timeout
// (QUIC_MAX_IDLE_TIMEOUT), which marks them as closed after inactivity.
//
// The session of a closed connection stays in the socket's session map until
// no handler uses its streams (see hasHandlerStreams()).
void SocketQuicServerPollOperation::cleanupClosedSessions() {
    auto it = sessions_.begin();
    while (it != sessions_.end()) {
        if (it->second->isClosed()
                && !it->second->hasCompletedStreams()
                && !it->second->hasHandlerStreams()) {
#ifdef DEBUG
            it->second->dbgSetReaped();
#endif
            // Report the close before erasing so the persistent-session teardown
            // path is not lost when this is the only place the session is reaped
            // (e.g. a session that closed without any reset/abandon event).
            // Any response transmission results are taken first so that they are
            // delivered before the close fails the session's remaining watches.
            collectResponseSendResults(it->first, *it->second);
            reportSessionClose(it->first, *it->second);
            // why the session ended, for diagnostics (qore#7443); formatted only for a session that closes
            qore_async_io_log(QORE_LOG_LEVEL_DEBUG, "QUIC: server session %lld closed: %s", (long long)it->first,
                QuicSession::getCloseReasonName(it->second->getCloseReason()));
            // Unregister the session's CIDs and release any half-read body InputStream
            // thread assignments at reap time: destruction runs on whatever thread drops
            // the last shared_ptr (a foreign thread's transient ref — e.g.
            // cancelQuicStreamRead() during a service stop — can hold the session past
            // this reap), so deferring cleanup to the destructor leaves late packets
            // routable and half-read streams assigned to the I/O thread (qore#9115).
            it->second->unregisterFromDispatcher();
            it->second->cleanupStreamInputStreams();
            sock->priv->socket->priv->removeQuicSession(it->first);
            it = sessions_.erase(it);
        } else {
#ifdef DEBUG
            if (it->second->isClosed()) {
                it->second->dbgNoteKept();
            }
#endif
            ++it;
        }
    }
}

bool SocketQuicServerPollOperation::drainSessions() {
    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    uint8_t close_buf[1280];
    // set if a session is still open after this pass
    bool open = false;
    for (auto& entry : sessions_) {
        QuicSession& session = *entry.second;
        if (session.isClosed()) {
            continue;
        }
        // the client opens no new request stream (RFC 9114 section 5.2)
        {
            ExceptionSink notice_xsink;
            session.submitDrainNotice(&notice_xsink);
            notice_xsink.clear();
        }
        // a request is left while the application has a stream, and also once the handler is done with the stream
        // (cleanupStream() removed its record) until the response on it has been sent and acknowledged: a
        // CONNECTION_CLOSE sent before then would discard the response, and the client would see the connection close
        // without it (qore#9042)
        if (session.hasActiveApplicationStreams() || session.hasCompletedStreams()
                || session.hasDispatchedStreams() || session.hasOpenRequestStreams()) {
            open = true;
            continue;
        }
        // the session has no request left: CONNECTION_CLOSE (RFC 9000 section 10.2), as abort() does; best
        // effort, as the peer may be gone
        {
            ExceptionSink shutdown_xsink;
            session.submitShutdown(&shutdown_xsink);
            shutdown_xsink.clear();
        }
#ifdef DEBUG
        // a test holds the I/O thread here, before the CONNECTION_CLOSE is sent, to have it arrive when the client is
        // between its send and its next read (qore#9267)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Http3DrainClose);
#endif
        if (fd >= 0) {
            ssize_t close_len = session.writeConnectionClose(close_buf, sizeof(close_buf));
            if (close_len > 0) {
                struct sockaddr_storage remote_addr;
                socklen_t remote_addrlen;
                session.getRemoteAddrCopy(remote_addr, remote_addrlen);
                (void)sendto(fd, close_buf, static_cast<size_t>(close_len), 0,
                    reinterpret_cast<const struct sockaddr*>(&remote_addr), remote_addrlen);
            }
        }
        session.markClosed();
        session.cleanupStreamInputStreams();
    }
    // the closed sessions are reaped and their close reported
    cleanupClosedSessions();
    // the drain is done when every session is closed: a closed session can do no more I/O, so a handler that still
    // holds one of its streams (until it sees the close) has nothing left that the drain could wait for
    return !open;
}

void SocketQuicServerPollOperation::collectResponseSendResults(int64_t session_id, QuicSession& session) {
    for (auto& r : session.takeResponseSendResults()) {
        lifecycle_send_results_.push_back({session_id, r.first, r.second});
    }
}

void SocketQuicServerPollOperation::collectEndedTunnels(int64_t session_id, const QuicSession& session) {
    // reported before the close of the session, which would give the Queues of these tunnels a second end
    for (int64_t stream_id : session.getEndedServerTunnels()) {
        lifecycle_released_tunnels_.emplace_back(session_id, stream_id);
    }
}

void SocketQuicServerPollOperation::collectSessionLifecycleEvents() {
    // Called on the I/O thread with sock->priv->m held.  Folds two cheap
    // per-session checks: drain peer-reset reports and detect newly-closed
    // sessions (closed-but-not-yet-reaped sessions are reported here; reaped
    // ones are reported in cleanupClosedSessions()).  reportCloseIfNew() is
    // one-shot per session, so the two paths never double-report.
    for (auto& entry : sessions_) {
        std::vector<int64_t> resets = entry.second->takePendingPeerResetReports();
        for (int64_t stream_id : resets) {
            lifecycle_peer_resets_.emplace_back(entry.first, stream_id);
        }
        for (int64_t stream_id : entry.second->takeReleasedServerTunnels()) {
            lifecycle_released_tunnels_.emplace_back(entry.first, stream_id);
        }
        collectResponseSendResults(entry.first, *entry.second);
        reportSessionClose(entry.first, *entry.second);
    }
}

void SocketQuicServerPollOperation::reportSessionClose(int64_t session_id, QuicSession& session) {
    if (!session.reportCloseIfNew()) {
        return;
    }
    session.releaseConnectionSlot();
    ASYNC_IO_TRACE("SocketQuicServerPollOperation::reportSessionClose session closed=%lld\n", (long long)session_id);
    collectEndedTunnels(session_id, session);
    session.endReads();
    session.cleanupStreamInputStreams();
    lifecycle_closed_sessions_.push_back(session_id);
}

QoreHashNode* SocketQuicServerPollOperation::continuePoll(ExceptionSink* xsink) {
    // the I/O thread writes what the sessions have to send at the end of the cycle: the stream credit that the
    // consume hooks of the WebSocket frame states grant meanwhile needs no wake-up (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral(&sock->getIoIdentityHash());
    AutoLocker al(sock->priv->m);

    if (!sock->priv->socket->priv->isOpen()) {
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return nullptr;
    }

    while (true) {
        switch (qcs_state) {
            case QCS::HANDSHAKE_RECV: {
                // Initial state: drain packets until we have at least one session
                while (true) {
                    int rv = recvAndProcessPacket(xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (rv == SOCK_POLLIN) {
                        break;  // EAGAIN — no more data
                    }
                }

                if (sessions_.empty()) {
                    // a draining server with no session left is done (qore#5899)
                    if (sock->priv->http_draining.load(std::memory_order_acquire)) {
                        qcs_state = QCS::CLOSED;
                        qore_socket_poll_claim::releaseLocked(this);
                        return nullptr;
                    }
                    // Didn't get a valid Initial packet yet
                    return getSocketPollInfoHash(xsink, SOCK_POLLIN);
                }

                // We have at least one session; coalesced timer + write + send
                {
                    ngtcp2_tstamp min_expiry;
                    processTimersAndSendAll(min_expiry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }

                    // Move to the main reading state
                    qcs_state = QCS::READING;

                    // Compute QUIC-aware poll timeout from handshake timers
                    // (retransmission PTO may already be pending from handshake)
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, min_expiry, xsink);
                    }
                    return poll_info.release();
                }
            }

            case QCS::READING: {
                // Drain all available packets from the socket buffer FIRST.
                // This ensures QUIC DATAGRAM frames (which may arrive in the
                // same batch as HEADERS) are buffered in datagram_queues_
                // before any handler is dispatched via headers-only or
                // completed-stream checks below.
                while (true) {
                    QuicSession* target = nullptr;
                    int rv = recvAndProcessPacket(xsink, &target);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (rv == SOCK_POLLIN) {
                        break;  // EAGAIN — no more data
                    }
                }

                // Surface per-session lifecycle events (peer stream resets and
                // session closes) seen while draining packets above, so the
                // controller can tear down a persistent dedicated handler thread
                // on a multiplexed connection.  Done before the early-return
                // completed-stream checks so it runs on every READING poll.
                collectSessionLifecycleEvents();

                // a draining server closes each session that has no request left, and is done when none is left
                // (qore#5899)
                if (sock->priv->http_draining.load(std::memory_order_acquire)) {
                    if (drainSessions()) {
                        qcs_state = QCS::CLOSED;
                        qore_socket_poll_claim::releaseLocked(this);
                        return nullptr;
                    }
                }

                // Headers-only mode: check for streams with HEADERS complete
                // (either from this drain or a previous cycle)
                {
                    bool handled = false;
                    QoreHashNode* rv = checkHeadersOnlyDispatch(handled, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (handled) {
                        return rv;
                    }
                }

                // Check all sessions for completed streams (after draining)
                for (auto& entry : sessions_) {
                    auto& session = entry.second;
                    if (session->hasCompletedStreams()) {
                        auto stream = session->takeCompletedStream();
                        cached_stream_ = std::make_unique<CachedStream>();
                        cached_stream_->session_id = session->getSessionId();
                        cached_stream_->stream = std::move(stream);
                        cached_stream_->session = session;
                        qcs_state = QCS::REQUEST_READY;
                        qore_socket_poll_claim::releaseLocked(this);
                        return nullptr;  // goal reached
                    }
                }

                // Process InputStreams for all sessions with active streams
                for (auto& entry : sessions_) {
                    if (entry.second->hasActiveStreamInputStreams()) {
                        printd(5, "SocketQuicServerPollOperation::continuePoll() session %lld has active InputStreams\n",
                            (long long)entry.first);
                        entry.second->processStreamInputStreams(xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                    }
                }

                // the data that bounded CONNECT stream queues had no room for goes to them as they have room, and
                // its stream credit is sent in the pass below (issue #5877)
                for (auto& entry : sessions_) {
                    if (entry.second->hasPendingConnectStreamQueues()) {
                        entry.second->drainConnectStreamQueues();
                    }
                    // the WebSocket frame states whose decoding waited for the handler to take a message go on; their
                    // stream credit is sent in the pass below
                    if (entry.second->hasConnectStreamFrameStatesToResume()) {
                        entry.second->resumeConnectStreamFrameStates();
                    }
                }

                // Coalesced: timer + write + send for all sessions (single pass)
                {
                    ngtcp2_tstamp min_expiry;
                    int srv = processTimersAndSendAll(min_expiry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }

                    // Check again for completed streams (after send)
                    for (auto& entry : sessions_) {
                        auto& session = entry.second;
                        if (session->hasCompletedStreams()) {
                            auto stream = session->takeCompletedStream();
                            cached_stream_ = std::make_unique<CachedStream>();
                            cached_stream_->session_id = session->getSessionId();
                            cached_stream_->session = session;
                            cached_stream_->stream = std::move(stream);
                            qcs_state = QCS::REQUEST_READY;
                            qore_socket_poll_claim::releaseLocked(this);
                            return nullptr;  // goal reached
                        }
                    }

                    // Periodically clean up closed sessions (amortized O(n/CLEANUP_INTERVAL))
                    bool cleanup_due = ++cleanup_counter_ >= CLEANUP_INTERVAL;
#ifdef DEBUG
                    // dbg_quic_cleanup_every_pass() (qore#9740)
                    cleanup_due = cleanup_due || qore_dbg_quic_cleanup_every_pass.load(std::memory_order_acquire);
#endif
                    if (cleanup_due) {
                        cleanup_counter_ = 0;
                        cleanupClosedSessions();
                    }

                    // Register for POLLIN always; add POLLOUT only when the UDP
                    // socket itself has backpressure (sendto returned EAGAIN).
                    // Do NOT add POLLOUT for hasPendingWrite() — UDP sockets are
                    // always writable, so POLLOUT would cause a busy-loop spinning
                    // between continuePoll() and poll() while waiting for ACKs to
                    // open the congestion window.  POLLIN (for ACKs) plus the QUIC
                    // timer timeout (for PTO retransmission) is sufficient.
                    int events = SOCK_POLLIN;
                    if (srv == SOCK_POLLOUT) {
                        events |= SOCK_POLLOUT;
                    }

                    // Collect extra fds from all sessions with active pollable InputStreams
                    std::vector<std::pair<int, int>> extra_fds;
                    // a pumped body that can be read now but has no descriptor to wait for
                    bool needs_timed_pass = false;
                    for (auto& entry : sessions_) {
                        if (entry.second->needsTimedInputStreamPass()) {
                            needs_timed_pass = true;
                        }
                        entry.second->getExtraFds(extra_fds);
                    }

                    // Compute QUIC-aware poll timeout hint from timer expiries
                    ReferenceHolder<QoreHashNode> poll_info(xsink);
                    if (!extra_fds.empty()) {
                        poll_info = getSocketPollInfoHash(xsink, events, extra_fds);
                    } else {
                        poll_info = getSocketPollInfoHash(xsink, events);
                    }
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, min_expiry, xsink);
                        // a connection with a pumped body waiting for its client is checked in time (qore#7280)
                        for (auto& entry : sessions_) {
                            int ms = entry.second->getInputStreamPollTimeoutMs();
                            if (ms < 0) {
                                continue;
                            }
                            QoreValue ptv = poll_info->getKeyValue("poll_timeout_ms");
                            if (ptv.isNullOrNothing() || ptv.getAsBigInt() > ms) {
                                poll_info->setKeyValue("poll_timeout_ms", static_cast<int64_t>(ms), xsink);
                            }
                        }
                        // If there are active InputStreams that can be read now and have no
                        // descriptor to wait for, use a small poll timeout so the I/O thread
                        // reads from them periodically without busy-looping; a body that waits
                        // for the peer's credit or for its descriptor needs no timed pass
                        // (qoretechnologies/qore#7654)
                        if (needs_timed_pass) {
                            QoreValue ptv = poll_info->getKeyValue("poll_timeout_ms");
                            int64_t current_ms = ptv.isNullOrNothing() ? INT64_MAX
                                : ptv.getAsBigInt();
                            if (current_ms > 1) {
                                poll_info->setKeyValue("poll_timeout_ms",
                                    static_cast<int64_t>(1), xsink);
                            }
                        }
                    }
                    return poll_info.release();
                }
            }

            case QCS::REQUEST_READY:
            case QCS::HEADERS_READY: {
                // Already reached goal; if called again, go back to reading
                // Flush pending writes (ACKs, handshake responses, flow control)
                // for ALL sessions before checking for more streams.  Without
                // this, handshake responses for sessions created during the
                // initial packet drain are delayed until the state transitions
                // to READING, stalling concurrent client connections.
                // NOTE: do NOT drain packets here — the socket is in blocking
                // mode (restored by checkHeadersOnlyDispatch), so recvfrom()
                // would block.  Draining happens in READING after the
                // non-blocking transition.
                {
                    ngtcp2_tstamp min_expiry;
                    if (processTimersAndSendAll(min_expiry, xsink) < 0 || *xsink) {
                        return nullptr;
                    }
                }
                // Check for headers-only dispatch first
                if (headers_only_) {
                    for (auto& entry : sessions_) {
                        auto stream = entry.second->takeHeadersReadyStreamCopy();
                        if (stream) {
                            cached_stream_ = std::make_unique<CachedStream>();
                            cached_stream_->session_id = entry.second->getSessionId();
                            cached_stream_->stream = std::move(stream);
                            cached_stream_->session = entry.second;
                            qcs_state = QCS::HEADERS_READY;
                            return nullptr;
                        }
                    }
                }
                // Check all sessions for more completed streams
                for (auto& entry : sessions_) {
                    auto& session = entry.second;
                    if (session->hasCompletedStreams()) {
                        auto stream = session->takeCompletedStream();
                        cached_stream_ = std::make_unique<CachedStream>();
                        cached_stream_->session_id = session->getSessionId();
                        cached_stream_->stream = std::move(stream);
                        cached_stream_->session = session;
                        qcs_state = QCS::REQUEST_READY;
                        return nullptr;
                    }
                }
                cached_stream_.reset();
                qcs_state = QCS::READING;
                if (!set_non_block) {
                    if (sock->priv->setNonBlock(xsink)) {
                        return nullptr;
                    }
                    set_non_block = true;
                    // Set OS-level non-blocking mode for QUIC raw UDP I/O
                    if (sock->priv->socket->priv->set_non_blocking(true, xsink)) {
                        qore_socket_poll_claim::releaseLocked(this);
                        return nullptr;
                    }
                }
                continue;
            }

            default:
                xsink->raiseException("QUIC-POLL-ERROR", "invalid server poll state: %d", static_cast<int>(qcs_state.load()));
                return nullptr;
        }
    }
}

// ============================================================
// SocketQuicSendResponsePollOperation
// ============================================================

SocketQuicSendResponsePollOperation::SocketQuicSendResponsePollOperation(
    ExceptionSink* xsink, QoreSocketObject* sock,
    int64_t session_id, int64_t stream_id, int status_code,
    const QoreHashNode* headers,
    const AbstractQoreNode* body)
    : SocketPollSocketOperationBase(sock), stream_id_(stream_id), status_code_(status_code) {
    AutoLocker al(sock->priv->m);

    // Validate socket
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    // Get the QUIC session by session_id from the socket
    quic_session = sock->priv->socket->priv->getQuicSession(session_id);
    if (!quic_session) {
        xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
            (long long)session_id);
        return;
    }

    // a header with several values is one field per value; a value that cannot be converted to UTF-8 is refused
    // before anything is sent
    if (qore_get_http_header_pairs(headers, header_map_, xsink)) {
        return;
    }

    // Copy body data so session mutation can be deferred to continuePoll().
    if (body) {
        qore_type_t body_type = body->getType();
        if (body_type == NT_BINARY) {
            const BinaryNode* b = static_cast<const BinaryNode*>(body);
            if (b->size()) {
                SimpleRefHolder<BinaryNode> tmp(new BinaryNode);
                tmp->append(b->getPtr(), b->size());
                body_ = tmp.release();
            }
        } else if (body_type == NT_STRING) {
            // note: safe; body is a node: qpp or qore_socket_get_data_body_node() makes a node of an inline short
            // string
            const QoreStringNode* str = static_cast<const QoreStringNode*>(body);
            if (str->size()) {
                SimpleRefHolder<BinaryNode> tmp(new BinaryNode);
                tmp->append(str->c_str(), str->size());
                body_ = tmp.release();
            }
        }
    }

    // Set non-blocking guard flag on QoreSocketObject
    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Set OS-level non-blocking mode on the fd — required because QUIC uses
    // raw recvfrom()/sendto() on the UDP socket
    if (sock->priv->socket->priv->set_non_blocking(true, xsink)) {
        qore_socket_poll_claim::releaseLocked(this);
        return;
    }

    // Copy the remote peer address from the QUIC session for sendto()
    quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);

    // Copy per-session local address for source IP pinning (multi-homed servers)
    quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);

    // Cache local address (family + port); per-packet destination IP is
    // extracted from pktinfo control messages in recvAndProcessPackets()
    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    local_addrlen_ = sizeof(local_addr_);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local_addr_), &local_addrlen_) < 0) {
        xsink->raiseErrnoException("QUIC-ERROR", errno, "getsockname() failed in send-response setup");
        qore_socket_poll_claim::releaseLocked(this);
        return;
    }
    if (enableQuicPktinfo(fd, local_addr_.ss_family) < 0) {
        printd(0, "SocketQuicSendResponsePollOperation: enableQuicPktinfo() failed: errno=%d (%s)\n",
            errno, strerror(errno));
    }

    qcs_state = QCS::NONE;
}

const char* SocketQuicSendResponsePollOperation::getStateImpl() const {
    switch (qcs_state) {
        case QCS::NONE: return "initializing";
        case QCS::SENDING: return "sending";
        case QCS::FLUSHING: return "flushing";
        case QCS::SENT: return "sent";
        default: return "unknown";
    }
}

//! Sends the datagrams of a QUIC response operation, keeping those not sent (qore#7414)
/** The datagrams not sent are kept by the session (QuicSession::sendPackets()).

    @return 0 if all were sent, SOCK_POLLOUT if the socket's buffer is full, QUIC_SEND_BACKOFF if they are sent again
    at the session's QuicSession::getSendRetryAt() (which lowers @p next_expiry to it), -1 if an exception was raised
*/
static int sendKeepingUnsent(QuicSession& session, int fd, QuicPacketBatch& batch,
        const struct sockaddr_storage& peer_addr, socklen_t peer_addrlen, const struct sockaddr_storage& local_addr,
        socklen_t local_addrlen, ngtcp2_tstamp& next_expiry, const char* op, ExceptionSink* xsink) {
    [[maybe_unused]] int count = batch.size();
    QuicSendResult rc = session.sendPackets(fd, batch, reinterpret_cast<const struct sockaddr*>(&peer_addr),
        peer_addrlen, reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen);
    switch (rc) {
        case QuicSendResult::Sent:
            return 0;
        case QuicSendResult::WaitWritable:
            printd(1, "%s::sendPendingPackets(): QUIC send blocked (%d packets)\n", op, count);
            return SOCK_POLLOUT;
        case QuicSendResult::Backoff: {
            ngtcp2_tstamp retry_at = session.getSendRetryAt();
            if (retry_at < next_expiry) {
                next_expiry = retry_at;
            }
            return QUIC_SEND_BACKOFF;
        }
        case QuicSendResult::Error:
            break;
    }
    xsink->raiseErrnoException("QUIC-SEND-ERROR", errno, "sendto/sendmmsg() failed");
    return -1;
}

int SocketQuicSendResponsePollOperation::sendPendingPackets(
    ngtcp2_tstamp& next_expiry, ExceptionSink* xsink) {
    // Refresh cached peer address if path migration has occurred.
    //
    // IMPORTANT: SINGLE-THREADED ASSUMPTION.  This check-then-copy sequence is safe
    // ONLY because this function runs exclusively in the single-threaded server poll
    // loop.  If the server I/O model ever becomes multi-threaded, the hasPathMigrated()
    // check, getRemoteAddrCopy(), and clearPathMigrated() calls must be made atomic
    // (e.g. via a combined getAndClearMigratedAddr() method under the session lock).
    //
    // hasPathMigrated() is a lock-free atomic check (near-zero cost on the common
    // non-migration path).  When migration is detected, getRemoteAddrCopy() acquires
    // the session lock to read the new address atomically.  The migration_gen_ counter
    // provides eventual consistency — if a second migration occurs between check and
    // copy, the flag will be set again and the next call will refresh the cache.
    if (quic_session->hasPathMigrated()) {
        quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);
        quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);
        quic_session->clearPathMigrated();
    }

    // Coalesced timer check + packet generation under a single lock; the datagrams that earlier sends of the session
    // did not send come first (qore#7414)
    pkt_batch_.clear();
    auto result = quic_session->processTimerAndWrite(pkt_batch_, xsink);
    if (result.error) {
        pkt_batch_.clear();
        return -1;
    }
    next_expiry = result.next_expiry;

    if (pkt_batch_.empty()) {
        return 0;
    }

    // Re-check migration after packet generation: writePacketsLocked() takes the
    // addresses of the connection's current path, which changes on a server-side
    // passive migration, and sets path_migrated_.  The datagrams written here carry
    // their own path (a PATH_CHALLENGE or PATH_RESPONSE for another path is sent to
    // it, qore#7847); these addresses are those of any datagram without one.
    if (quic_session->hasPathMigrated()) {
        quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);
        quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);
        quic_session->clearPathMigrated();
    }

    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();

    return sendKeepingUnsent(*quic_session, fd, pkt_batch_, peer_addr_, peer_addrlen_, send_local_addr_,
        send_local_addrlen_, next_expiry, "SocketQuicSendResponsePollOperation", xsink);
}

int SocketQuicSendResponsePollOperation::recvAndProcessPackets(ExceptionSink* xsink) {
    QoreDatagramDispatcher* dispatcher = sock->priv->socket->priv->getQuicDispatcher(xsink);
    if (!dispatcher) {
        return -1;
    }
    return recvAndDispatchQuicPackets(
        qore_socket_ops(sock->priv->socket).getDescriptor(),
        *dispatcher,
        local_addr_, local_addrlen_,
        recv_buf_, sizeof(recv_buf_), sock->priv->socket->priv, xsink);
}

QoreHashNode* SocketQuicSendResponsePollOperation::continuePoll(ExceptionSink* xsink) {
    AutoLocker al(sock->priv->m);

    if (!sock->priv->socket->priv->isOpen()) {
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return nullptr;
    }

    // Guard against continuePoll() after abort() has reset quic_session
    if (!quic_session) {
        xsink->raiseException("QUIC-POLL-ERROR", "QUIC send-response session has been aborted");
        return nullptr;
    }

    while (true) {
        switch (qcs_state) {
            case QCS::NONE: {
                const void* body_ptr = body_ ? body_->getPtr() : nullptr;
                size_t body_len = body_ ? body_->size() : 0;

                // Submit the response to the HTTP/3 layer on the controller thread.
                int rv = quic_session->submitResponse(stream_id_, status_code_, header_map_, body_ptr, body_len,
                    xsink);
                if (rv && !*xsink) {
                    xsink->raiseException("QUIC-ERROR", "failed to submit HTTP/3 response: rv=%d", rv);
                }
                if (*xsink) {
                    return nullptr;
                }

                // Snapshot migration generation when SENDING state begins.
                send_migration_gen_ = quic_session->getMigrationGen();
                qcs_state = QCS::SENDING;
                continue;
            }

            case QCS::SENDING: {
                // Read any incoming ACKs to update flow control windows
                recvAndProcessPackets(xsink);
                if (*xsink) {
                    return nullptr;
                }

                // Coalesced: timer check + packet generation + next expiry
                ngtcp2_tstamp next_expiry;
                int rv = sendPendingPackets(next_expiry, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv == SOCK_POLLOUT || rv == QUIC_SEND_BACKOFF) {
                    // Register for both read (ACKs) and write (more data); POLLOUT only for a full socket buffer:
                    // datagrams kept after a send that failed with ENOBUFS are sent again at next_expiry, as a UDP
                    // socket is writable all the while (qore#7414)
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink,
                        rv == SOCK_POLLOUT ? SOCK_POLLIN | SOCK_POLLOUT : SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    return poll_info.release();
                }

                // Check if all data has been packetized and sent
                qcs_state = QCS::FLUSHING;
                // Register for both read (ACKs) and write (flush remaining)
                {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink,
                        SOCK_POLLIN | SOCK_POLLOUT), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    return poll_info.release();
                }
            }

            case QCS::FLUSHING: {
                // Check for peer disconnect before doing more work
                if (quic_session->isClosed()) {
                    qcs_state = QCS::SENT;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }

                // Read any incoming ACKs to update flow control windows
                recvAndProcessPackets(xsink);
                if (*xsink) {
                    return nullptr;
                }

                // Coalesced: timer check + packet generation + next expiry
                ngtcp2_tstamp next_expiry;
                int rv = sendPendingPackets(next_expiry, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv == SOCK_POLLOUT || rv == QUIC_SEND_BACKOFF) {
                    // POLLOUT only for a full socket buffer: datagrams kept after a send that failed with ENOBUFS
                    // are sent again at next_expiry, as a UDP socket is writable all the while (qore#7414)
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink,
                        rv == SOCK_POLLOUT ? SOCK_POLLIN | SOCK_POLLOUT : SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    return poll_info.release();
                }

                // Check if there's still more data to send (flow/congestion
                // control may have prevented all data from being written).
                // Wait only for POLLIN (ACKs from peer) to avoid busy-waiting
                // on POLLOUT (UDP sockets are always writable).
                if (quic_session->hasPendingWrite()) {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        // flow-control-blocked pending data: the unblocking ACK / MAX_STREAM_DATA wakes the
                        // operation, and the connection's timers are honoured meanwhile
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    return poll_info.release();
                }

                // If a connection migration occurred during this response, data
                // may have been sent to the OLD client address (fire-and-forget
                // UDP) and never received.  ngtcp2's retransmission will recover
                // it on the new path, but only if we keep the poll loop running.
                // Check both bytes_in_flight (connection-level retransmission
                // tracking) and isStreamFullyAcked (definitive stream-close signal)
                // to decide when it's safe to exit.
                if (quic_session->getMigrationGen() != send_migration_gen_) {
                    // Migration detected — wait until either:
                    // (a) stream_close callback has fired (all data ACKed), or
                    // (b) bytes_in_flight drops to 0 (all retransmissions complete)
                    if (!quic_session->isStreamFullyAcked(stream_id_)
                        && quic_session->getBytesInFlight() > 0) {
                        printd(5, "SocketQuicSendResponsePollOperation::continuePoll() "
                            "FLUSHING stream_id=" QLLD " migration detected, "
                            "waiting for ACKs (bytes_in_flight=%" PRIu64 ")\n",
                            (int64)stream_id_, quic_session->getBytesInFlight());
                        ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                        if (poll_info) {
                            setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                        }
                        return poll_info.release();
                    }
                    // the response is sent: release the records of the stream
                    quic_session->removeClosedStream(stream_id_);
                }

                // All data delivered —
                qcs_state = QCS::SENT;
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;
            }

            case QCS::SENT:
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;

            default:
                xsink->raiseException("QUIC-POLL-ERROR", "invalid send response poll state: %d", static_cast<int>(qcs_state.load()));
                return nullptr;
        }
    }
}

// ============================================================
// SocketQuicSendStreamingResponsePollOperation
// ============================================================

SocketQuicSendStreamingResponsePollOperation::SocketQuicSendStreamingResponsePollOperation(
    ExceptionSink* xsink, QoreSocketObject* sock,
    int64_t session_id, int64_t stream_id, int status_code,
    const QoreHashNode* headers,
    InputStream* input_stream, QoreObject* input_stream_obj, int64 chunk_size)
    : SocketPollSocketOperationBase(sock), session_id(session_id), stream_id(stream_id),
      status_code(status_code),
      input_stream(input_stream), input_stream_obj(input_stream_obj),
      chunk_size(chunk_size > 0 ? chunk_size : 16384),
      is_pollable(false) {
    if (!input_stream->isIoThreadSafe()) {
        xsink->raiseException("QUIC-ERROR", "InputStream is not I/O thread safe");
        return;
    }

    stream_fd = quic_input_stream_pollable_descriptor(input_stream, "QUIC-ERROR", xsink);
    if (*xsink) {
        return;
    }
    is_pollable = stream_fd >= 0;

    AutoLocker al(sock->priv->m);

    // Validate socket
    if (sock->priv->checkOpen(xsink)) {
        return;
    }

    // Get the QUIC session by session_id from the socket
    quic_session = sock->priv->socket->priv->getQuicSession(session_id);
    if (!quic_session) {
        xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
            (long long)session_id);
        return;
    }

    // a header with several values is one field per value; a value that cannot be converted to UTF-8 is refused
    // before anything is sent
    if (qore_get_http_header_pairs(headers, header_map, xsink)) {
        return;
    }

    // Set non-blocking guard flag on QoreSocketObject
    if (sock->priv->setNonBlock(xsink)) {
        return;
    }
    set_non_block = true;

    // Set OS-level non-blocking mode on the fd — required because QUIC uses
    // raw recvfrom()/sendto() on the UDP socket
    if (sock->priv->socket->priv->set_non_blocking(true, xsink)) {
        qore_socket_poll_claim::releaseLocked(this);
        return;
    }

    // Copy the remote peer address from the QUIC session for sendto()
    quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);

    // Copy per-session local address for source IP pinning (multi-homed servers)
    quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);

    // Cache local address
    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
    local_addrlen_ = sizeof(local_addr_);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local_addr_), &local_addrlen_) < 0) {
        xsink->raiseErrnoException("QUIC-ERROR", errno,
            "getsockname() failed in streaming send-response setup");
        qore_socket_poll_claim::releaseLocked(this);
        return;
    }
    if (enableQuicPktinfo(fd, local_addr_.ss_family) < 0) {
        printd(0, "SocketQuicSendStreamingResponsePollOperation: enableQuicPktinfo() failed: "
            "errno=%d (%s)\n", errno, strerror(errno));
    }

    // Thread affinity: QPP wrapper calls unassignThread() after construction
}

const char* SocketQuicSendStreamingResponsePollOperation::getStateImpl() const {
    switch (ss_state) {
        case QCS_SS::SUBMIT_HEADERS: return "submitting-headers";
        case QCS_SS::READ_CHUNK: return "reading-chunk";
        case QCS_SS::SEND_CHUNK: return "sending-chunk";
        case QCS_SS::FLUSH: return "flushing";
        case QCS_SS::RECV_ACK: return "receiving-ack";
        case QCS_SS::DONE: return "done";
        default: return "unknown";
    }
}

int SocketQuicSendStreamingResponsePollOperation::sendPendingPackets(
    ngtcp2_tstamp& next_expiry, ExceptionSink* xsink) {
    // Refresh cached peer address if path migration has occurred.
    // IMPORTANT: same single-threaded assumption as
    // SocketQuicSendResponsePollOperation::sendPendingPackets() — see comment there.
    if (quic_session->hasPathMigrated()) {
        quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);
        quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);
        quic_session->clearPathMigrated();
    }

    // Coalesced timer check + packet generation under a single lock; the datagrams that earlier sends of the session
    // did not send come first (qore#7414)
    pkt_batch_.clear();
    auto result = quic_session->processTimerAndWrite(pkt_batch_, xsink);
    if (result.error) {
        pkt_batch_.clear();
        return -1;
    }
    next_expiry = result.next_expiry;

    if (pkt_batch_.empty()) {
        return 0;
    }

    // Re-check migration after packet generation: writePacketsLocked() takes the
    // addresses of the connection's current path, which changes on a server-side
    // passive migration, and sets path_migrated_.  The datagrams written here carry
    // their own path (a PATH_CHALLENGE or PATH_RESPONSE for another path is sent to
    // it, qore#7847); these addresses are those of any datagram without one.
    if (quic_session->hasPathMigrated()) {
        quic_session->getRemoteAddrCopy(peer_addr_, peer_addrlen_);
        quic_session->getLocalAddrCopy(send_local_addr_, send_local_addrlen_);
        quic_session->clearPathMigrated();
    }

    int fd = qore_socket_ops(sock->priv->socket).getDescriptor();

    return sendKeepingUnsent(*quic_session, fd, pkt_batch_, peer_addr_, peer_addrlen_, send_local_addr_,
        send_local_addrlen_, next_expiry, "SocketQuicSendStreamingResponsePollOperation", xsink);
}

int SocketQuicSendStreamingResponsePollOperation::recvAndProcessPackets(ExceptionSink* xsink) {
    QoreDatagramDispatcher* dispatcher = sock->priv->socket->priv->getQuicDispatcher(xsink);
    if (!dispatcher) {
        return -1;
    }
    return recvAndDispatchQuicPackets(
        qore_socket_ops(sock->priv->socket).getDescriptor(),
        *dispatcher,
        local_addr_, local_addrlen_,
        recv_buf_, sizeof(recv_buf_), sock->priv->socket->priv, xsink);
}

// sets the poll timeout of an operation's poll info to at most the given time in milliseconds
static void quic_poll_info_limit_timeout(QoreHashNode& rv, int ms, ExceptionSink* xsink) {
    QoreValue ptv = rv.getKeyValue("poll_timeout_ms");
    if (ptv.isNullOrNothing() || ptv.getAsBigInt() > ms) {
        rv.setKeyValue("poll_timeout_ms", static_cast<int64>(ms), xsink);
    }
}

// a streamed response that waits for its client is bounded by the connection's minimum rate while the connection's
// bounds are set, as the sends of handler threads (Socket::checkQuicStreamSendRate()) and the bodies that the I/O
// thread pumps are (qore#7280)
QoreHashNode* SocketQuicSendStreamingResponsePollOperation::waitForClient(QoreHashNode* poll_info,
        ExceptionSink* xsink) {
    // the poll info is freed if memory cannot be allocated while it is updated (qore#8772)
    ReferenceHolder<QoreHashNode> rv(poll_info, xsink);
    if (!rv || !quic_session || !quic_session->hasInputStreamSendBound()) {
        return rv.release();
    }
    rate_waiting = true;
    // the rate of the connection is that of its bounds; the bodies that a verdict ends are cancelled by the check
    bool verdict;
    if (quic_session->checkStreamSendRate(stream_id, true, 0, 0, verdict)) {
        rv = nullptr;
        endForRate(xsink);
        return nullptr;
    }
    // checked again in time without a socket event: a client that acknowledges nothing sends nothing
    int ms = quic_session->getSendRateCheckIntervalMs();
    if (ms >= 0) {
        quic_poll_info_limit_timeout(**rv, ms, xsink);
    }
    return rv.release();
}

bool SocketQuicSendStreamingResponsePollOperation::endClientWait() {
    if (!rate_waiting) {
        return false;
    }
    rate_waiting = false;
    if (!quic_session) {
        return false;
    }
    bool verdict;
    return quic_session->checkStreamSendRate(stream_id, false, 0, 0, verdict);
}

void SocketQuicSendStreamingResponsePollOperation::endForRate(ExceptionSink* xsink) {
    rate_waiting = false;
    long long min_rate = quic_session ? static_cast<long long>(quic_session->getSendMinRate()) : 0;
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: HTTP/3 response on stream %lld ended: the client took "
        "less than the minimum rate of %lld bytes/s", (long long)session_id, (long long)stream_id, min_rate);
    // the stream is cancelled through the socket's async-aware path, without the socket's lock; the error of the
    // cancellation cannot be handled further
    sock->priv->m.unlock();
    ExceptionSink cancel_xsink;
    qore_socket_object_private(sock).cancelQuicStreamAsync(session_id, stream_id, &cancel_xsink);
    cancel_xsink.clear();
    sock->priv->m.lock();
    xsink->raiseException("STREAM-SEND-TIMEOUT", "HTTP/3 stream %lld: the client took less than the minimum rate of "
        "%lld bytes/s; " QLLD " bytes of the response were read from its InputStream", (long long)stream_id, min_rate,
        (int64)bytes_read);
}

void SocketQuicSendStreamingResponsePollOperation::endRateWaitOnRelease() {
    if (rate_waiting) {
        rate_waiting = false;
        if (quic_session) {
            quic_session->endStreamSendRateWait(stream_id);
        }
    }
}

void SocketQuicSendStreamingResponsePollOperation::checkProgress() {
    if (!quic_session || !quic_session->hasInputStreamSendBound()) {
        return;
    }
    // the bytes of the stream that the client has acknowledged, and those read from the source: data that the client
    // does not take is not read, as the stream's send buffer holds it
    int64_t acked = quic_session->streamAckedBytes(stream_id);
    uint64_t progress = (acked > 0 ? static_cast<uint64_t>(acked) : 0) + bytes_read;
    if (progress > last_progress) {
        last_progress = progress;
        timeout_renewal = true;
    }
}

QoreHashNode* SocketQuicSendStreamingResponsePollOperation::continuePoll(ExceptionSink* xsink) {
    QoreHashNode* rv = continuePollIntern(xsink);
    {
        // the session is used under the socket's lock, as in continuePollIntern()
        AutoLocker al(sock->priv->m);
        // the progress of the response renews the controller's timeout while the connection's bounds are set, which
        // then bounds the time without progress, and the connection's minimum rate the progress (qore#7280)
        checkProgress();
        // a response that is done or has failed waits for its client no more
        if (!rv) {
            if (*xsink) {
                endRateWaitOnRelease();
            } else {
                endClientWait();
            }
        }
    }
    // a failed operation releases the stream at once, in the thread that holds it; so does one that is done, which a
    // wrapping operation (Http3ServerPollOperation) aborts later, possibly from another thread (qore#7280); an abort
    // or a release in another thread releases the stream for the thread that holds it (qore#8496)
    if ((*xsink || (!rv && ss_state == QCS_SS::DONE)) && input_stream) {
        // the error of the operation is reported; an error releasing the stream cannot be handled further
        ExceptionSink release_xsink;
        stream_claim.release(*input_stream, &release_xsink);
        release_xsink.clear();
        input_stream = nullptr;
    }
    return rv;
}

QoreHashNode* SocketQuicSendStreamingResponsePollOperation::continuePollIntern(ExceptionSink* xsink) {
    // a send that fails because the connection closed (also after a check of the connection, as another operation
    // of the session can close it) ends the response as in FLUSH: the client is gone (qore#8432)
    auto end_if_closed = [this, xsink]() {
        if (quic_session->isClosed()) {
            xsink->clear();
            ss_state = QCS_SS::DONE;
            qore_socket_poll_claim::releaseLocked(this);
        }
    };
    // Reassign the input stream to the current (worker) thread on first call
    if (stream_claim.startClaim()) {
        if (input_stream) {
            stream_claim.claim(*input_stream, xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    AutoLocker al(sock->priv->m);

    if (!sock->priv->socket->priv->isOpen()) {
        xsink->raiseException("QUIC-POLL-ERROR", "socket closed during poll operation");
        return nullptr;
    }

    // Guard against continuePoll() after abort()
    if (!quic_session) {
        xsink->raiseException("QUIC-POLL-ERROR", "QUIC streaming send session has been aborted");
        return nullptr;
    }

    auto cancel_stream = [&]() {
        sock->priv->m.unlock();
        ExceptionSink cancel_xsink;
        qore_socket_object_private(sock).cancelQuicStreamAsync(session_id, stream_id, &cancel_xsink);
        cancel_xsink.clear();
        sock->priv->m.lock();
    };

    while (true) {
        switch (ss_state) {
            case QCS_SS::SUBMIT_HEADERS: {
                // Submit the streaming response (headers only, deferred data reader)
                int rv = quic_session->submitResponseStreaming(stream_id, status_code, header_map, xsink);
                if (rv && !*xsink) {
                    xsink->raiseException("QUIC-ERROR", "failed to submit HTTP/3 streaming response: rv=%d", rv);
                }
                if (*xsink) {
                    return nullptr;
                }

                printd(5, "SocketQuicSendStreamingResponsePollOperation() headers submitted stream_id=%" PRId64
                    "\n", stream_id);
                ss_state = QCS_SS::READ_CHUNK;
                continue;
            }

            case QCS_SS::READ_CHUNK: {
                if (eof) {
                    // Send end-of-stream marker
                    int rv = quic_session->sendStreamData(stream_id, nullptr, 0, true, xsink);
                    if (*xsink) {
                        end_if_closed();
                        return nullptr;
                    }
                    if (rv == 1) {
                        // Buffer full, wait for ACKs
                        ss_state = QCS_SS::RECV_ACK;
                        continue;
                    }
                    ss_state = QCS_SS::FLUSH;
                    continue;
                }

                if (is_pollable) {
                    // Non-blocking read for pollable streams
                    assert(stream_fd >= 0);
                    struct pollfd pfd;
                    pfd.fd = stream_fd;
                    pfd.events = POLLIN;
                    pfd.revents = 0;
                    // a named pipe's end is reported by select(2) on Darwin (see QorePollCompat.h)
                    int poll_rv = qore_poll_compat(&pfd, 1, 0);
                    if (poll_rv < 0) {
                        xsink->raiseException("QUIC-ERROR", "poll() on stream fd failed: %s",
                            strerror(errno));
                        cancel_stream();
                        return nullptr;
                    }
                    if (poll_rv == 0) {
                        // the response waits for its source, not for its client, which a verdict reached while it
                        // waited for the client ends all the same (qore#7280)
                        if (endClientWait()) {
                            endForRate(xsink);
                            return nullptr;
                        }
                        // Stream not ready: register fd with event loop and
                        // retry reading on next continuePoll() call.
                        std::vector<std::pair<int, int>> extra_fds{{stream_fd, SOCK_POLLIN}};
                        ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink,
                            SOCK_POLLIN, extra_fds), xsink);
                        if (poll_info) {
                            setPollTimeoutFromExpiry(*poll_info, quic_session->getExpiry(), xsink);
                        }
                        return poll_info.release();
                    }

                    // Stream FD is readable — do non-blocking read
                    SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
                    if (chunk->preallocate(chunk_size, xsink)) {
                        cancel_stream();
                        return nullptr;
                    }
                    int64 count = input_stream->checkCount(input_stream->readNonBlock(
                        const_cast<void*>(chunk->getPtr()), chunk_size, xsink), chunk_size, xsink);
                    if (*xsink) {
                        cancel_stream();
                        return nullptr;
                    }
                    if (count == 0) {
                        // poll said readable but read returned 0 → EOF
                        eof = true;
                        continue;
                    }
                    chunk->setSize(count);
                    bytes_read += static_cast<uint64_t>(count);
                    current_chunk = chunk.release();
                } else {
                    // Non-pollable streams: release the socket lock before
                    // reading to avoid blocking the I/O thread if the
                    // InputStream implementation performs blocking I/O
                    sock->priv->m.unlock();
                    current_chunk = input_stream->readHelper(chunk_size, xsink);
                    sock->priv->m.lock();
                    // Re-validate session after re-acquiring lock (abort() may
                    // have been called while the lock was released)
                    if (!quic_session) {
                        if (!*xsink) {
                            xsink->raiseException("QUIC-POLL-ERROR",
                                "QUIC streaming send session was aborted during InputStream read");
                        }
                        return nullptr;
                    }
                    if (*xsink) {
                        cancel_stream();
                        return nullptr;
                    }
                    if (!current_chunk) {
                        eof = true;
                        continue;
                    }
                    bytes_read += current_chunk->size();
                }

                printd(5, "SocketQuicSendStreamingResponsePollOperation::continuePoll() "
                    "read chunk size=%zu\n", current_chunk->size());
                ss_state = QCS_SS::SEND_CHUNK;
                continue;
            }

            case QCS_SS::SEND_CHUNK: {
                // a closed connection ends the response as in FLUSH: the client is gone, and the stream's send buffer
                // may be full, which sendStreamData() reports as an error on a closed connection (qore#8432)
                if (quic_session->isClosed()) {
                    ss_state = QCS_SS::DONE;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }
                int rv = quic_session->sendStreamData(stream_id, current_chunk->getPtr(),
                    current_chunk->size(), false, xsink);
                if (*xsink) {
                    end_if_closed();
                    return nullptr;
                }
                if (rv == 1) {
                    // Buffer full (backpressure) — wait for ACKs before retrying
                    ss_state = QCS_SS::RECV_ACK;
                    continue;
                }
                current_chunk = nullptr;
                ss_state = QCS_SS::FLUSH;
                continue;
            }

            case QCS_SS::FLUSH: {
                // Check for peer disconnect
                if (quic_session->isClosed()) {
                    ss_state = QCS_SS::DONE;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }

                // Read any incoming ACKs to update flow control windows
                recvAndProcessPackets(xsink);
                if (*xsink) {
                    return nullptr;
                }

                // Coalesced: timer check + packet generation + next expiry
                ngtcp2_tstamp next_expiry;
                int rv = sendPendingPackets(next_expiry, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if (rv == SOCK_POLLOUT || rv == QUIC_SEND_BACKOFF) {
                    // POLLOUT only for a full socket buffer: datagrams kept after a send that failed with ENOBUFS
                    // are sent again at next_expiry, as a UDP socket is writable all the while (qore#7414)
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink,
                        rv == SOCK_POLLOUT ? SOCK_POLLIN | SOCK_POLLOUT : SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    // the data waits for the client (qore#7280)
                    return waitForClient(poll_info.release(), xsink);
                }

                // Check if there's still more data to send
                if (quic_session->hasPendingWrite()) {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        // flow-control-blocked pending data: the unblocking ACK / MAX_STREAM_DATA wakes the
                        // operation, and the connection's timers are honoured meanwhile
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    // the data waits for the client's acknowledgements or credit (qore#7280)
                    return waitForClient(poll_info.release(), xsink);
                }

                if (eof) {
                    // All done
                    ss_state = QCS_SS::DONE;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }

                // More data to read
                ss_state = QCS_SS::READ_CHUNK;
                continue;
            }

            case QCS_SS::RECV_ACK: {
                // Read incoming ACKs
                recvAndProcessPackets(xsink);
                if (*xsink) {
                    return nullptr;
                }

                // Coalesced: timer check + packet generation + send
                ngtcp2_tstamp next_expiry;
                {
                    sendPendingPackets(next_expiry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }

                // a connection closed while the response waited for the client ends it as in FLUSH (qore#8432)
                if (quic_session->isClosed()) {
                    ss_state = QCS_SS::DONE;
                    qore_socket_poll_claim::releaseLocked(this);
                    return nullptr;
                }

                // Retry the previous send/EOF operation
                if (eof && !current_chunk) {
                    // Was trying to send EOF marker
                    int rv = quic_session->sendStreamData(stream_id, nullptr, 0, true, xsink);
                    if (*xsink) {
                        end_if_closed();
                        return nullptr;
                    }
                    if (rv != 1) {
                        // Buffer drained; proceed to flush
                        ss_state = QCS_SS::FLUSH;
                        continue;
                    }
                    // Still full — fall through to yield below
                } else if (current_chunk) {
                    // Retry sending the chunk
                    int rv = quic_session->sendStreamData(stream_id,
                        current_chunk->getPtr(), current_chunk->size(), false, xsink);
                    if (*xsink) {
                        end_if_closed();
                        return nullptr;
                    }
                    if (rv != 1) {
                        // Buffer drained; proceed to flush
                        current_chunk = nullptr;
                        ss_state = QCS_SS::FLUSH;
                        continue;
                    }
                    // Still full — fall through to yield below
                } else {
                    // No pending send — go back to read
                    ss_state = QCS_SS::READ_CHUNK;
                    continue;
                }

                // Buffer still full — yield to event loop and wait for ACKs, which the client sends (qore#7280)
#ifdef DEBUG
                // tests close the connection while the response waits here (qore#8432)
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicStreamingResponseFull);
#endif
                {
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                    if (poll_info) {
                        setPollTimeoutFromExpiry(*poll_info, next_expiry, xsink);
                    }
                    return waitForClient(poll_info.release(), xsink);
                }
            }

            case QCS_SS::DONE:
                qore_socket_poll_claim::releaseLocked(this);
                return nullptr;

            default:
                xsink->raiseException("QUIC-POLL-ERROR",
                    "invalid streaming send response poll state: %d",
                    static_cast<int>(ss_state));
                return nullptr;
        }
    }
}
