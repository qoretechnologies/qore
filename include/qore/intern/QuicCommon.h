/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QuicCommon.h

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

#ifndef _QORE_QUICCOMMON_H
#define _QORE_QUICCOMMON_H

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <unordered_set>
#include <vector>

#include "qore/intern/QoreThreadScratch.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <sys/types.h>
#include <sys/socket.h>

// macOS requires __APPLE_USE_RFC_3542 (set globally via CMakeLists.txt
// compile definition) to expose IPV6_PKTINFO/in6_pktinfo in <netinet/in.h>.
#include <netinet/in.h>

//! Maximum packets per sendmmsg() batch for QUIC I/O
constexpr int QUIC_COMMON_MAX_SEND_BATCH = 64;

//! Maximum QUIC packet length (UDP payload)
constexpr size_t QUIC_COMMON_MAX_PKTLEN = 1500;

//! The network path of a datagram in a QuicPacketBatch: the address it is sent to, and the local address it is sent
//! from
/** @since %Qore 3.0
*/
struct QuicPacketPath {
    //! the destination address
    struct sockaddr_storage remote;
    //! the length of \c remote
    socklen_t remotelen = 0;
    //! the source address, or none (\c locallen 0)
    struct sockaddr_storage local;
    //! the length of \c local, or 0 for none
    socklen_t locallen = 0;
    //! true if this was the connection's current path when its datagrams were written (see sendQuicPacketsBatch())
    bool current = false;

    //! Returns true if this is the path of the given addresses and kind
    DLLLOCAL bool equals(const struct sockaddr* r, socklen_t rlen, const struct sockaddr* l, socklen_t llen,
            bool cur) const {
        return current == cur && remotelen == rlen && locallen == llen && !memcmp(&remote, r, rlen)
            && (!llen || !memcmp(&local, l, llen));
    }
};

#ifdef DEBUG
//! Debug-only, for tests: the number of new paths that QuicPacketBatch::addPacket() records after which recording the
//! next new path fails with std::bad_alloc (a path already in the batch is not counted), or 0 for none; per thread
DLLLOCAL inline thread_local int qore_quic_test_batch_path_fail = 0;
#endif

//! Flat packet buffer for batched QUIC packet I/O
/** Eliminates per-packet heap allocations by storing all packets in a single
    contiguous buffer.  The buffer and offset vector grow as needed and are
    reused across calls.  After warmup, writePackets() + sendQuicPacketsBatch()
    require zero heap allocations per poll cycle.

    A datagram can have a path of its own (a server connection writes datagrams for more than one path: the
    PATH_CHALLENGE of a path being validated, the PATH_RESPONSE to a probe, and the datagrams of its current path):
    sendQuicPacketsBatch() sends it to the address of that path, and a datagram without one to the address given to
    it (qore#7847).

    @since %Qore 3.0
*/
struct QuicPacketBatch {
    //! the index of a datagram without a path of its own in \c pkt_paths
    static constexpr uint16_t NoPath = 0xffff;

    //! Flat buffer holding all packet data end-to-end
    std::vector<uint8_t> buf;
    //! Per-packet start offsets and lengths (grows dynamically)
    std::vector<uint32_t> pkt_offsets;
    std::vector<uint16_t> pkt_lengths;
    //! Per-packet index in \c paths, or NoPath
    std::vector<uint16_t> pkt_paths;
    //! The distinct paths of the datagrams of the batch (usually one)
    std::vector<QuicPacketPath> paths;

    //! Reserve typical capacity on construction (avoids first-use realloc)
    DLLLOCAL QuicPacketBatch() {
        buf.reserve(8 * QUIC_COMMON_MAX_PKTLEN);
        pkt_offsets.reserve(QUIC_COMMON_MAX_SEND_BATCH);
        pkt_lengths.reserve(QUIC_COMMON_MAX_SEND_BATCH);
        pkt_paths.reserve(QUIC_COMMON_MAX_SEND_BATCH);
    }

    //! Append a packet to the batch
    DLLLOCAL void addPacket(const uint8_t* data, size_t len) {
        assert(len <= QUIC_COMMON_MAX_PKTLEN);
        // Clamp to max packet length in release builds (assert stripped by -DNDEBUG)
        if (len > QUIC_COMMON_MAX_PKTLEN) {
            printd(0, "QuicPacketBatch::addPacket() WARNING: packet truncated from %zu to %zu bytes\n",
                len, QUIC_COMMON_MAX_PKTLEN);
            len = QUIC_COMMON_MAX_PKTLEN;
        }
        // the per-packet vectors stay the same size: what an allocation failure added is removed before it is
        // rethrown
        size_t count = pkt_offsets.size();
        size_t bytes = buf.size();
        try {
            pkt_offsets.push_back(static_cast<uint32_t>(bytes));
            pkt_lengths.push_back(static_cast<uint16_t>(len));
            pkt_paths.push_back(NoPath);
            buf.insert(buf.end(), data, data + len);
        } catch (...) {
            pkt_offsets.resize(count);
            pkt_lengths.resize(count);
            pkt_paths.resize(count);
            buf.resize(bytes);
            throw;
        }
    }

    //! Append a packet that is sent to the given address, from the given local address if \a local_len is not 0
    /** @param current true if the address is that of the connection's current path when the packet is written

        The batch is unchanged if an allocation fails.
    */
    DLLLOCAL void addPacket(const uint8_t* data, size_t len, const struct sockaddr* remote, socklen_t remote_len,
            const struct sockaddr* local, socklen_t local_len, bool current = false) {
        addPacket(data, len);
        if (!remote_len || remote_len > sizeof(struct sockaddr_storage)
                || local_len > sizeof(struct sockaddr_storage)) {
            return;
        }
        try {
            pkt_paths.back() = pathIndex(remote, remote_len, local, local_len, current);
        } catch (...) {
            // the packet just added is removed: none of its vectors allocates when it shrinks
            buf.resize(pkt_offsets.back());
            pkt_offsets.pop_back();
            pkt_lengths.pop_back();
            pkt_paths.pop_back();
            throw;
        }
    }

    //! Append packet @p i of @p other, with its path
    DLLLOCAL void addPacketFrom(const QuicPacketBatch& other, int i) {
        const QuicPacketPath* path = other.packetPath(i);
        if (path) {
            addPacket(other.packetData(i), other.packetLen(i), reinterpret_cast<const struct sockaddr*>(&path->remote),
                path->remotelen, reinterpret_cast<const struct sockaddr*>(&path->local), path->locallen,
                path->current);
        } else {
            addPacket(other.packetData(i), other.packetLen(i));
        }
    }

    //! Returns the index of packet @p i's path in \c paths, or NoPath if it has none
    DLLLOCAL uint16_t packetPathIndex(int i) const {
        assert(i >= 0 && i < static_cast<int>(pkt_paths.size()));
        return pkt_paths[i];
    }

    //! Returns the path of packet @p i, or nullptr if it has none (it is sent to the address given for the batch)
    DLLLOCAL const QuicPacketPath* packetPath(int i) const {
        uint16_t p = packetPathIndex(i);
        return p == NoPath ? nullptr : &paths[p];
    }

    //! Returns true if a datagram of the batch has a path of its own
    DLLLOCAL bool hasPaths() const {
        return !paths.empty();
    }

    //! Get pointer to packet data by index
    DLLLOCAL const uint8_t* packetData(int i) const {
        assert(i >= 0 && i < static_cast<int>(pkt_offsets.size()));
        return buf.data() + pkt_offsets[i];
    }
    //! Get packet length by index
    DLLLOCAL size_t packetLen(int i) const {
        assert(i >= 0 && i < static_cast<int>(pkt_lengths.size()));
        return pkt_lengths[i];
    }

    //! Reset for reuse (keeps allocated memory)
    DLLLOCAL void clear() {
        buf.clear();
        pkt_offsets.clear();
        pkt_lengths.clear();
        pkt_paths.clear();
        paths.clear();
    }

    //! Remove the first @a count packets (already sent)
    /** Compacts the buffer in-place.  O(remaining_data) but only called
        on partial sends, which are rare under normal operation.
    */
    DLLLOCAL void removeFront(int count) {
        assert(count >= 0 && count <= size());
        if (count == 0) {
            return;
        }
        if (count >= size()) {
            clear();
            return;
        }
        // Byte offset where unsent data starts
        uint32_t byte_start = pkt_offsets[count];
        size_t remaining_bytes = buf.size() - byte_start;
        if (remaining_bytes > 0) {
            memmove(buf.data(), buf.data() + byte_start, remaining_bytes);
        }
        buf.resize(remaining_bytes);
        // Shift offset/length arrays
        int remaining = size() - count;
        for (int i = 0; i < remaining; ++i) {
            pkt_offsets[i] = pkt_offsets[i + count] - byte_start;
            pkt_lengths[i] = pkt_lengths[i + count];
            pkt_paths[i] = pkt_paths[i + count];
        }
        pkt_offsets.resize(remaining);
        pkt_lengths.resize(remaining);
        pkt_paths.resize(remaining);
    }

    //! Returns true if no packets are buffered
    DLLLOCAL bool empty() const { return pkt_offsets.empty(); }
    //! Returns the number of packets in the batch
    DLLLOCAL int size() const { return static_cast<int>(pkt_offsets.size()); }

    //! Exchanges the packets of this batch with those of @p other; does not allocate
    DLLLOCAL void swap(QuicPacketBatch& other) noexcept {
        buf.swap(other.buf);
        pkt_offsets.swap(other.pkt_offsets);
        pkt_lengths.swap(other.pkt_lengths);
        pkt_paths.swap(other.pkt_paths);
        paths.swap(other.paths);
    }

private:
    //! Returns the index of the given path in \c paths, adding it if it is not there
    DLLLOCAL uint16_t pathIndex(const struct sockaddr* remote, socklen_t remote_len, const struct sockaddr* local,
            socklen_t local_len, bool current) {
        // the datagrams of a path come one after the other: the last path is checked first
        for (size_t i = paths.size(); i > 0; --i) {
            if (paths[i - 1].equals(remote, remote_len, local, local_len, current)) {
                return static_cast<uint16_t>(i - 1);
            }
        }
#ifdef DEBUG
        if (qore_quic_test_batch_path_fail && !--qore_quic_test_batch_path_fail) {
            throw std::bad_alloc();
        }
#endif
        // a batch has fewer datagrams than NoPath, so it cannot have that many paths
        assert(paths.size() < NoPath);
        paths.emplace_back();
        QuicPacketPath& path = paths.back();
        memcpy(&path.remote, remote, remote_len);
        path.remotelen = remote_len;
        if (local_len) {
            memcpy(&path.local, local, local_len);
        }
        path.locallen = local_len;
        path.current = current;
        return static_cast<uint16_t>(paths.size() - 1);
    }
};

//! Maximum size of ancillary data buffer for sendmsg() source address pinning
/** Large enough for IP_PKTINFO (28 bytes on Linux), IPV6_PKTINFO (~36 bytes),
    or IP_SENDSRCADDR (macOS/FreeBSD, ~20 bytes), plus CMSG alignment padding.

    @since %Qore 3.0
*/
constexpr size_t QUIC_SEND_CMSG_BUF_SIZE = 64;
// each buffer of an array of them is aligned for a cmsghdr (CMSG_FIRSTHDR())
static_assert(QUIC_SEND_CMSG_BUF_SIZE % alignof(struct cmsghdr) == 0,
    "QUIC_SEND_CMSG_BUF_SIZE must be a multiple of the alignment of struct cmsghdr");

//! Check whether a sockaddr holds a wildcard (any) address
/** Returns true for INADDR_ANY (0.0.0.0) or in6addr_any (::).
    Used to skip source-address pinning when the session was created with
    a wildcard local address (i.e. the kernel should choose the source IP).

    @param addr address to check
    @return true if the address is a wildcard, false otherwise

    @since %Qore 3.0
*/
inline bool isWildcardAddr(const struct sockaddr* addr) {
    if (addr->sa_family == AF_INET) {
        auto* sin = reinterpret_cast<const struct sockaddr_in*>(addr);
        return sin->sin_addr.s_addr == INADDR_ANY;
    } else if (addr->sa_family == AF_INET6) {
        auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(addr);
        return memcmp(&sin6->sin6_addr, &in6addr_any, sizeof(in6addr_any)) == 0;
    }
    return false;
}

//! Build sendmsg() control message to pin the source IP address
/** Populates a cmsg buffer suitable for sendmsg()/sendmmsg() to force the
    outgoing packet's source IP to match the per-session local address captured
    at connection creation.

    Platform handling:
    - Linux IPv4: IP_PKTINFO with ipi_spec_dst
    - macOS/FreeBSD IPv4: IP_SENDSRCADDR (== IP_RECVDSTADDR) with raw in_addr
    - All platforms IPv6: IPV6_PKTINFO with ipi6_addr

    Returns false (and sets out_len=0) for wildcard addresses — the kernel
    should choose the source IP in that case.

    @param local_addr  per-session local address (from QuicSession::getLocalAddrCopy)
    @param local_addrlen  address length
    @param cmsg_buf  output buffer (must be at least QUIC_SEND_CMSG_BUF_SIZE bytes)
    @param out_len  [out] set to the total msg_controllen to use, or 0 if no cmsg needed
    @return true if cmsg was built and should be attached, false if not needed

    @since %Qore 3.0
*/
inline bool buildSendCmsg(const struct sockaddr* local_addr, socklen_t local_addrlen,
                           void* cmsg_buf, size_t& out_len) {
    out_len = 0;

    // Don't pin source address for wildcard binds
    if (isWildcardAddr(local_addr)) {
        return false;
    }

    // Build a temporary msghdr to use CMSG macros for proper alignment
    struct msghdr msg{};
    msg.msg_control = cmsg_buf;
    msg.msg_controllen = QUIC_SEND_CMSG_BUF_SIZE;

    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    if (!cmsg) {
        return false;
    }

    if (local_addr->sa_family == AF_INET) {
        auto* sin = reinterpret_cast<const struct sockaddr_in*>(local_addr);
#ifdef IP_PKTINFO
        cmsg->cmsg_level = IPPROTO_IP;
        cmsg->cmsg_type = IP_PKTINFO;
        cmsg->cmsg_len = CMSG_LEN(sizeof(struct in_pktinfo));
        auto* pi = reinterpret_cast<struct in_pktinfo*>(CMSG_DATA(cmsg));
        memset(pi, 0, sizeof(*pi));
        pi->ipi_spec_dst = sin->sin_addr;
        out_len = CMSG_SPACE(sizeof(struct in_pktinfo));
        return true;
#elif defined(IP_RECVDSTADDR)
        // macOS/FreeBSD: IP_SENDSRCADDR == IP_RECVDSTADDR
        cmsg->cmsg_level = IPPROTO_IP;
        cmsg->cmsg_type = IP_RECVDSTADDR;
        cmsg->cmsg_len = CMSG_LEN(sizeof(struct in_addr));
        auto* dst = reinterpret_cast<struct in_addr*>(CMSG_DATA(cmsg));
        *dst = sin->sin_addr;
        out_len = CMSG_SPACE(sizeof(struct in_addr));
        return true;
#else
        return false;
#endif
    } else if (local_addr->sa_family == AF_INET6) {
        auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(local_addr);
        cmsg->cmsg_level = IPPROTO_IPV6;
        cmsg->cmsg_type = IPV6_PKTINFO;
        cmsg->cmsg_len = CMSG_LEN(sizeof(struct in6_pktinfo));
        auto* pi6 = reinterpret_cast<struct in6_pktinfo*>(CMSG_DATA(cmsg));
        memset(pi6, 0, sizeof(*pi6));
        pi6->ipi6_addr = sin6->sin6_addr;
        out_len = CMSG_SPACE(sizeof(struct in6_pktinfo));
        return true;
    }

    return false;
}

#ifdef DEBUG
//! Debug-only: counts datagrams sent to an address for the QUIC test clock (see qore_quic_test_advance_clock())
/** @param fd the socket the datagrams were sent with
    @param addr the destination address, or nullptr for the peer of a connected socket
    @param addrlen the length of \a addr
    @param count the number of datagrams to be sent; datagrams are counted before they are sent, and those that
    were not sent are taken back with qore_quic_test_take_back_sent()

    @return true if the datagrams were counted: only while datagrams are counted (see
    qore_quic_test_count_datagrams()), and only for an address that has a key
*/
DLLLOCAL bool qore_quic_test_note_sent(int fd, const struct sockaddr* addr, socklen_t addrlen, int count);

//! Debug-only: takes back datagrams that qore_quic_test_note_sent() counted and that were not sent
/** Called only when qore_quic_test_note_sent() counted them, also if datagrams stopped being counted meanwhile;
    wakes those waiting for the datagrams of the process to be read, as the datagrams taken back were not sent

    @param fd the socket the datagrams were to be sent with
    @param addr the destination address, or nullptr for the peer of a connected socket
    @param addrlen the length of \a addr
    @param count the number of datagrams that were not sent
*/
DLLLOCAL void qore_quic_test_take_back_sent(int fd, const struct sockaddr* addr, socklen_t addrlen, int count)
    noexcept;

//! Debug-only: the error that a test makes the next send of datagrams on a socket fail with, or 0
/** See qore_quic_test_set_send_hook(); called before each send system call of sendQuicPacketsBatch()
*/
DLLLOCAL int qore_quic_test_send_error(int fd, const struct sockaddr* addr);

//! Debug-only: returns true if a test makes the server's session with the given client fail when it writes
/** See qore_quic_test_set_server_errors(); true once for each time that it was set
*/
DLLLOCAL bool qore_quic_test_session_error(const struct sockaddr* addr);

//! Debug-only: the error that a test makes the next receive call of an HTTP/3 server on a socket fail with, or 0
/** See qore_quic_test_set_server_errors()
*/
DLLLOCAL int qore_quic_test_receive_error(int fd);

//! Debug-only: sets the errors of qore_quic_test_session_error() and qore_quic_test_receive_error()
/** @param client_port the port of the client whose session fails once, or 0
    @param server_port the port of the server's socket whose receive calls fail, or 0
    @param receives how many receive calls fail
    @param err the error that they fail with
*/
DLLLOCAL void qore_quic_test_set_server_errors(int client_port, int server_port, int receives, int err);

//! Debug-only: a server's session of which no datagram can be sent ends after its idle timeout divided by this number
/** With 1, the default, as in a release build; a larger number makes sure in a test that the session does not end with
    the idle timer of its client, which gets nothing in that time either
*/
DLLLOCAL void qore_quic_test_set_send_limit_divisor(int divisor);

//! Debug-only: true while the current thread sends the datagrams of Socket::flushQuicPendingData()
/** So that a test can fail the sends of that operation alone (dbg_quic_fail_sends(), qore#7414)
*/
DLLLOCAL bool qore_quic_test_flush_sending();

//! Debug-only: marks the current thread as sending the datagrams of Socket::flushQuicPendingData() while it exists
class QuicTestFlushSending {
public:
    DLLLOCAL QuicTestFlushSending();
    DLLLOCAL ~QuicTestFlushSending();

    QuicTestFlushSending(const QuicTestFlushSending&) = delete;
    QuicTestFlushSending& operator=(const QuicTestFlushSending&) = delete;
};

//! Debug-only: marks the current thread as sending the datagrams of a QUIC client poll operation while it exists
/** So that a test can hold the thread with the \c "quic-client-sent" hold point of dbg_http_hold_at() after
    sendQuicPacketsKeepingUnsent() sent datagrams of the operation's batch and before it removes them from the batch
    (qore#9552); nested uses restore the operation of the enclosing one
*/
class QuicTestClientSending {
public:
    //! @param sock the socket of the operation (QoreSocketObject), the target of the hold point
    DLLLOCAL QuicTestClientSending(const void* sock);
    DLLLOCAL ~QuicTestClientSending();

    QuicTestClientSending(const QuicTestClientSending&) = delete;
    QuicTestClientSending& operator=(const QuicTestClientSending&) = delete;

private:
    const void* prev;
};

//! Debug-only: called by sendQuicPacketsKeepingUnsent() after it sent datagrams and before it removes them from the
//! batch; holds the thread at the \c "quic-client-sent" hold point if it is armed for the operation whose datagrams
//! the thread sends (see QuicTestClientSending, qore#9552)
DLLLOCAL void qore_quic_test_batch_sent();

//! Debug-only: receives the datagrams of a UDP socket that has none as the QUIC poll operations do
/** For the test of the receive buffers that cannot be allocated: the socket must have no datagram to receive, as
    there is no session to dispatch it to.

    @return 0 if no datagram was received, -1 if an exception was raised in \a xsink
*/
DLLLOCAL int qore_quic_test_recv_dispatch(int fd, ExceptionSink* xsink);

//! Debug-only: counts datagrams received on a socket for the QUIC test clock (see qore_quic_test_advance_clock())
/** @param fd the socket the datagrams were received on
    @param src the source address of the datagrams
    @param count the number of datagrams received
*/
DLLLOCAL void qore_quic_test_note_received(int fd, const struct sockaddr* src, int count);

//! Debug-only: counts the datagrams of a sendQuicPacketsBatch() call as sent before they are sent
/** A receiver in another thread can read and count a datagram before the call returns, and a count of what was
    received above what was sent was taken for datagrams sent before they were counted (see
    qore_quic_test_advance_clock()).  The datagrams that were not sent are taken back when the call returns, on every
    path, and only if they were counted: datagrams can start being counted during the call.
*/
class QuicTestSentCount {
public:
    //! Counts @p total datagrams as sent; @p sent is the number of datagrams sent when the call returns
    DLLLOCAL QuicTestSentCount(int fd, const struct sockaddr* addr, socklen_t addrlen, int total, const int& sent)
            : fd(fd), addr(addr), addrlen(addrlen), total(total), sent(sent),
            counted(total > 0 && qore_quic_test_note_sent(fd, addr, addrlen, total)) {
    }

    DLLLOCAL ~QuicTestSentCount() {
        if (counted && sent < total) {
            // the caller reads errno after sendQuicPacketsBatch() returns -1; the take-back's system calls must not
            // change it
            int saved_errno = errno;
            qore_quic_test_take_back_sent(fd, addr, addrlen, total - sent);
            errno = saved_errno;
        }
    }

    QuicTestSentCount(const QuicTestSentCount&) = delete;
    QuicTestSentCount& operator=(const QuicTestSentCount&) = delete;

private:
    int fd;
    const struct sockaddr* addr;
    socklen_t addrlen;
    int total;
    const int& sent;
    bool counted;
};
#endif

//! Sends the datagrams [@p begin, @p end) of a QuicPacketBatch to one address
/** Uses sendmmsg() on Linux for efficiency; falls back to sendmsg()/sendto()
    loop on macOS/FreeBSD.  Uses stack-allocated mmsghdr/iovec arrays (no heap
    allocations) since batch size is bounded by QUIC_COMMON_MAX_SEND_BATCH.
    sendQuicPacketsBatch() calls it for each run of datagrams of the same path.

    When @a local_addr is provided (non-null, non-wildcard), attaches a cmsg
    control message to each outgoing packet to pin the source IP address.
    This is required for multi-homed QUIC servers bound to wildcard addresses
    (0.0.0.0/::) to ensure the source IP matches the per-session local address
    captured at connection creation.  Without this, the kernel's routing table
    may choose a different source IP, causing ngtcp2 path validation failures
    on the client side.

    Client-side call sites pass nullptr (the default) since connected UDP
    sockets already have the correct source IP from connect().

    @param fd socket file descriptor
    @param batch the packet batch
    @param begin the index of the first datagram to send
    @param end the index after the last datagram to send
    @param addr destination address, or nullptr for connected UDP sockets
    @param addrlen destination address length, or 0 for connected UDP sockets
    @param local_addr per-session local address for source IP pinning, or nullptr
    @param local_addrlen local address length, or 0
    @param stop_error if not nullptr, receives the error that stopped a send after some of the datagrams were sent,
    or 0 if all were sent or the system call took fewer without an error (qore#7414)
    @return number of messages of the range sent, or -1 on error (errno set)

    @note in a debug build, the test hook of qore_quic_test_set_send_hook() is called once before each datagram is
    sent, on every platform; when it returns an error, the datagrams before it are sent, and the send stops with that
    error

    @since %Qore 3.0
*/
inline int sendQuicPacketsRange(int fd, const QuicPacketBatch& batch, int begin, int end,
                                const struct sockaddr* addr, socklen_t addrlen,
                                const struct sockaddr* local_addr, socklen_t local_addrlen, int* stop_error) {
    if (stop_error) {
        *stop_error = 0;
    }
    // Build cmsg template once (shared by all packets in this batch)
    // Zero-init to avoid valgrind warnings about CMSG_SPACE alignment padding
    alignas(alignof(struct cmsghdr)) uint8_t cmsg_template[QUIC_SEND_CMSG_BUF_SIZE] = {};
    size_t cmsg_len = 0;
    bool use_cmsg = local_addr && buildSendCmsg(local_addr, local_addrlen,
                                                 cmsg_template, cmsg_len);

    // offset counts the datagrams of the range from begin
    int total = end - begin;
    int offset = 0;
#ifdef DEBUG
    // the datagrams are counted as sent before they are sent, and those not sent are taken back on every return
    QuicTestSentCount sent_count(fd, addr, addrlen, total, offset);
#endif
#ifdef __linux__
    // All large arrays are per-thread heap scratch to avoid ~9KB of stack pressure per call.
    // This inline function is called from many sites; on the stack, the
    // inlined arrays compound with callers' own stack usage, triggering stack
    // protector failures under GCC 15+ (which enables -fstack-protector-strong
    // by default).  They are not static thread_local objects either, which would
    // take their size from the stack of every thread (see QoreThreadScratch).
    // Per-message cmsg buffers: each message needs its own copy because
    // sendmmsg() accesses all msg_control pointers during the single syscall.
    struct SendBatchScratch {
        alignas(alignof(struct cmsghdr)) uint8_t cmsg_bufs[QUIC_COMMON_MAX_SEND_BATCH][QUIC_SEND_CMSG_BUF_SIZE];
        struct mmsghdr msgs[QUIC_COMMON_MAX_SEND_BATCH];
        struct iovec iovecs[QUIC_COMMON_MAX_SEND_BATCH];
    };
    QoreThreadScratch<SendBatchScratch> scratch;
    if (!scratch) {
        errno = ENOMEM;
        return -1;
    }
    auto& cmsg_bufs = scratch->cmsg_bufs;
    auto& msgs = scratch->msgs;
    auto& iovecs = scratch->iovecs;

    while (offset < total) {
        int batch_size = std::min(total - offset, QUIC_COMMON_MAX_SEND_BATCH);
        memset(msgs, 0, sizeof(struct mmsghdr) * batch_size);

        for (int i = 0; i < batch_size; ++i) {
            iovecs[i].iov_base = const_cast<uint8_t*>(batch.packetData(begin + offset + i));
            iovecs[i].iov_len = batch.packetLen(begin + offset + i);
            msgs[i].msg_hdr.msg_name = const_cast<struct sockaddr*>(addr);
            msgs[i].msg_hdr.msg_namelen = addrlen;
            msgs[i].msg_hdr.msg_iov = &iovecs[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
            if (use_cmsg) {
                memcpy(cmsg_bufs[i], cmsg_template, cmsg_len);
                msgs[i].msg_hdr.msg_control = cmsg_bufs[i];
                msgs[i].msg_hdr.msg_controllen = cmsg_len;
            }
        }

        int sent;
        // the datagrams that this system call is to send; fewer than the chunk when a test fails a datagram of it
        int sendable = batch_size;
#ifdef DEBUG
        // the test hook is called for each datagram, as with sendmsg()/sendto() below, so that a test can fail any
        // datagram of a batch on every platform
        int test_error = 0;
        for (int i = 0; i < batch_size; ++i) {
            test_error = qore_quic_test_send_error(fd, addr);
            if (test_error) {
                sendable = i;
                break;
            }
        }
        if (test_error && !sendable) {
            errno = test_error;
            sent = -1;
        } else
#endif
        {
            do {
                sent = sendmmsg(fd, msgs, static_cast<unsigned int>(sendable), 0);
            } while (sent < 0 && errno == EINTR);
        }
        if (sent < 0) {
            // If prior batches succeeded, return partial count instead of error
            if (offset > 0) {
                if (stop_error) {
                    *stop_error = errno;
                }
                break;
            }
            return -1;  // nothing sent
        }
        offset += sent;
#ifdef DEBUG
        if (test_error && sent == sendable) {
            // the datagram that the test failed stops the send with its error
            if (stop_error) {
                *stop_error = test_error;
            }
            break;
        }
#endif
        if (sent < batch_size) {
            break;  // partial send — stop batching
        }
    }
#else
    // macOS/FreeBSD: sendmsg()/sendto() loop fallback
    while (offset < total) {
        ssize_t sent;
#ifdef DEBUG
        int test_error = qore_quic_test_send_error(fd, addr);
        if (test_error) {
            errno = test_error;
            sent = -1;
        } else
#endif
        if (use_cmsg) {
            // Use sendmsg() to attach cmsg for source address pinning
            struct iovec iov;
            iov.iov_base = const_cast<uint8_t*>(batch.packetData(begin + offset));
            iov.iov_len = batch.packetLen(begin + offset);

            struct msghdr msg{};
            msg.msg_name = const_cast<struct sockaddr*>(addr);
            msg.msg_namelen = addrlen;
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            // Reuse the cmsg template buffer — sendmsg() completes synchronously
            msg.msg_control = cmsg_template;
            msg.msg_controllen = cmsg_len;

            do {
                sent = sendmsg(fd, &msg, 0);
            } while (sent < 0 && errno == EINTR);
        } else {
            do {
                sent = sendto(fd, batch.packetData(begin + offset), batch.packetLen(begin + offset), 0,
                              addr, addrlen);
            } while (sent < 0 && errno == EINTR);
        }
        if (sent < 0) {
            if (offset > 0) {
                // partial send — return what we sent
                if (stop_error) {
                    *stop_error = errno;
                }
                break;
            }
            return -1;  // nothing sent
        }
        ++offset;
    }
#endif
    return offset;
}

//! Batch-send UDP datagrams from a QuicPacketBatch
/** Sends each datagram that has a path of its own (QuicPacketBatch::packetPath()) to the address of its path, from
    its local address when it has one (otherwise from @p local_addr), and the others to @p addr; the datagrams of a
    path that follow one another are sent with one call of sendQuicPacketsRange() (qore#7847)

    The datagrams of a path that was not the connection's current path when they were written (QuicPacketPath::current:
    a PATH_CHALLENGE to a path being validated, a PATH_RESPONSE to a probe) that cannot be sent because of an error
    other than EAGAIN, EWOULDBLOCK and ENOBUFS (an unreachable network, a packet filter) are counted as sent and lost,
    as on the way, and the send goes on with the next datagrams: the address is the peer's or the network's, and an
    error for it must not stop the datagrams of the connection's path.  Such an error for the current path, or for the
    datagrams without a path, ends the send with -1 and the error in errno, also when datagrams before them were
    sent.

    @param fd socket file descriptor
    @param batch the packet batch to send
    @param addr destination address of the datagrams without a path, or nullptr for connected UDP sockets
    @param addrlen destination address length, or 0 for connected UDP sockets
    @param local_addr per-session local address for source IP pinning, or nullptr
    @param local_addrlen local address length, or 0
    @param stop_error if not nullptr, receives the error that stopped a send after some of the datagrams were sent,
    or 0 if all were sent or the system call took fewer without an error (qore#7414)
    @return number of messages sent, or -1 on error (errno set)

    @since %Qore 3.0
*/
inline int sendQuicPacketsBatch(int fd, const QuicPacketBatch& batch,
                                const struct sockaddr* addr, socklen_t addrlen,
                                const struct sockaddr* local_addr = nullptr,
                                socklen_t local_addrlen = 0, int* stop_error = nullptr) {
    int total = batch.size();
    if (!batch.hasPaths()) {
        return sendQuicPacketsRange(fd, batch, 0, total, addr, addrlen, local_addr, local_addrlen, stop_error);
    }
    if (stop_error) {
        *stop_error = 0;
    }
    int sent_total = 0;
    for (int begin = 0; begin < total;) {
        uint16_t p = batch.packetPathIndex(begin);
        int end = begin + 1;
        while (end < total && batch.packetPathIndex(end) == p) {
            ++end;
        }
        const QuicPacketPath* path = batch.packetPath(begin);
        const struct sockaddr* to = addr;
        socklen_t tolen = addrlen;
        const struct sockaddr* from = local_addr;
        socklen_t fromlen = local_addrlen;
        if (path) {
            to = reinterpret_cast<const struct sockaddr*>(&path->remote);
            tolen = path->remotelen;
            if (path->locallen) {
                from = reinterpret_cast<const struct sockaddr*>(&path->local);
                fromlen = path->locallen;
            }
        }
        int stop = 0;
        int n = sendQuicPacketsRange(fd, batch, begin, end, to, tolen, from, fromlen, &stop);
        int err = n < 0 ? errno : stop;
        bool hard = err && err != EAGAIN && err != EWOULDBLOCK && err != ENOBUFS;
        if (hard && path && !path->current) {
            // an error for the address of a path that is not the connection's loses its datagrams only
            sent_total += end - begin;
            begin = end;
            continue;
        }
        if (n < 0) {
            // an error for the connection's path is reported at once, also after datagrams of other paths were sent
            if (!sent_total || hard) {
                errno = err;
                return -1;
            }
            // the datagrams before this range were sent: the send stops with this error, as within a range
            if (stop_error) {
                *stop_error = errno;
            }
            return sent_total;
        }
        sent_total += n;
        if (n < end - begin || stop) {
            if (stop_error) {
                *stop_error = stop;
            }
            return sent_total;
        }
        begin = end;
    }
    // Callers should check: return value < batch.size() means some packets were not sent; ngtcp2 has counted them
    // as sent, so they are kept and sent again (see sendQuicPacketsKeepingUnsent())
    return sent_total;
}

//! The delay before QUIC datagrams whose send failed with ENOBUFS are sent again (qore#7414)
/** ENOBUFS means that the output queue of the interface is full (macOS returns it for UDP sends).  No event reports
    that the queue drained: a UDP socket is writable all the while, so waiting for POLLOUT would spin.  The datagrams
    are therefore kept and sent again after a delay that starts at 1 ms and doubles with each failure in a row, up to
    128 ms; a send operation polls with the earlier of this time and the connection's next timer as its timeout.

    @since %Qore 3.0
*/
class QuicSendBackoff {
public:
    //! The delay after the first failure in a row, in nanoseconds
    static constexpr uint64_t FirstDelayNs = 1000000ULL;
    //! The longest delay, in nanoseconds
    static constexpr uint64_t MaxDelayNs = 128000000ULL;

    //! Records a send that failed with ENOBUFS at @p now; returns the time at which to send again
    DLLLOCAL uint64_t fail(uint64_t now) {
        delay_ns = delay_ns ? std::min(delay_ns * 2, MaxDelayNs) : FirstDelayNs;
        retry_at = now + delay_ns;
        return retry_at;
    }

    //! Records a send that did not fail with ENOBUFS
    DLLLOCAL void reset() {
        delay_ns = 0;
        retry_at = 0;
    }

    //! Returns true if the datagrams are not to be sent again yet at @p now
    DLLLOCAL bool waiting(uint64_t now) const {
        return retry_at && now < retry_at;
    }

    //! Returns the time at which to send again, or 0 if no send failed with ENOBUFS
    DLLLOCAL uint64_t retryAt() const {
        return retry_at;
    }

    //! Returns the current delay in nanoseconds, or 0 if no send failed with ENOBUFS
    DLLLOCAL uint64_t delay() const {
        return delay_ns;
    }

private:
    uint64_t delay_ns = 0;
    uint64_t retry_at = 0;
};

//! What a QUIC send operation does after sendQuicPacketsKeepingUnsent() (qore#7414)
enum class QuicSendResult {
    //! all datagrams were sent
    Sent,
    //! the socket's buffer is full: the datagrams not sent are sent when the socket is writable (POLLOUT)
    WaitWritable,
    //! the interface queue is full (ENOBUFS): the datagrams not sent are sent at QuicSendBackoff::retryAt()
    Backoff,
    //! the send failed with another error, in errno; the batch is unchanged
    Error,
};

//! Returns true if an error of a send or receive call on a UDP socket is an error of the socket itself
/** Such an error is the same for every address: the descriptor is not open (EBADF) or no socket (ENOTSOCK), the socket
    does not support the call (EOPNOTSUPP), or it was shut down (EPIPE, on Linux and macOS).

    Every other error belongs to one datagram, its address, or the state of the system at the time, and the next
    datagram, to the same address or to another one, can be sent: no route or an unreachable or refused address
    (ENETUNREACH, EHOSTUNREACH, EHOSTDOWN, ENETDOWN, ECONNREFUSED), a packet filter (EPERM, EACCES), an address that the
    system does not take, as the destination or as the source (EINVAL, EADDRNOTAVAIL, EAFNOSUPPORT), a datagram larger
    than the path takes (EMSGSIZE), or a shortage (ENOMEM, ENOBUFS).  A socket shared by the connections of a server
    must not end for them.

    @since %Qore 3.0
*/
inline bool isQuicSocketError(int err) {
    return err == EBADF || err == ENOTSOCK || err == EOPNOTSUPP || err == EPIPE;
}

//! Sends the datagrams of a batch, removes those sent from it, and returns how to send the others
/** ngtcp2 counts a datagram as sent when it writes it, so a datagram that is not sent is lost to the connection,
    which recovers it only with its loss recovery (PTO), with exponential backoff.  The datagrams that are not sent
    are therefore kept in @p batch, and the caller sends them before any that it writes after them.

    A send that failed with EAGAIN or EWOULDBLOCK, or took fewer datagrams without an error, is retried when the
    socket is writable; one that failed with ENOBUFS is retried after the delay of @p backoff, and until then this
    function sends nothing.  A send that failed with another error after some datagrams were sent is also retried
    when the socket is writable, and that send reports the error.

    @param fd the socket
    @param batch the datagrams to send; keeps those not sent
    @param backoff the delay of the sends that failed with ENOBUFS
    @param now the current QUIC timestamp (QuicSession::timestamp())
    @param addr destination address of the datagrams without a path of their own, or nullptr for connected UDP sockets
    @param addrlen destination address length, or 0 for connected UDP sockets
    @param local_addr per-session local address for source IP pinning, or nullptr
    @param local_addrlen local address length, or 0

    @since %Qore 3.0
*/
inline QuicSendResult sendQuicPacketsKeepingUnsent(int fd, QuicPacketBatch& batch, QuicSendBackoff& backoff,
        uint64_t now, const struct sockaddr* addr, socklen_t addrlen, const struct sockaddr* local_addr = nullptr,
        socklen_t local_addrlen = 0) {
    if (batch.empty()) {
        return QuicSendResult::Sent;
    }
    if (backoff.waiting(now)) {
        return QuicSendResult::Backoff;
    }
    int stop_error = 0;
    int sent = sendQuicPacketsBatch(fd, batch, addr, addrlen, local_addr, local_addrlen, &stop_error);
#ifdef DEBUG
    if (sent > 0) {
        // the caller reads errno after the send
        int saved_errno = errno;
        qore_quic_test_batch_sent();
        errno = saved_errno;
    }
#endif
    int err;
    if (sent < 0) {
        err = errno;
    } else {
        batch.removeFront(sent);
        if (batch.empty()) {
            backoff.reset();
            return QuicSendResult::Sent;
        }
        err = stop_error;
    }
    if (err == ENOBUFS) {
        backoff.fail(now);
        return QuicSendResult::Backoff;
    }
    backoff.reset();
    if (sent < 0 && err != EAGAIN && err != EWOULDBLOCK) {
        errno = err;
        return QuicSendResult::Error;
    }
    return QuicSendResult::WaitWritable;
}

//! Enable per-packet destination address reporting (IP_PKTINFO / IPV6_PKTINFO)
/** Required for correct QUIC path validation on multi-homed hosts where the
    socket is bound to a wildcard address (0.0.0.0/::). Without this,
    getsockname() returns the wildcard, but pktinfo provides the actual
    destination IP for each received packet.

    @param fd socket file descriptor
    @param family address family (AF_INET or AF_INET6)
    @return 0 on success, -1 on failure (errno set)

    @since %Qore 3.0
*/
inline int enableQuicPktinfo(int fd, int family) {
    int val = 1;
    if (family == AF_INET) {
#ifdef IP_PKTINFO
        return setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &val, sizeof(val));
#elif defined(IP_RECVDSTADDR)
        return setsockopt(fd, IPPROTO_IP, IP_RECVDSTADDR, &val, sizeof(val));
#else
        return -1;
#endif
    } else if (family == AF_INET6) {
#ifdef IPV6_RECVPKTINFO
        return setsockopt(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &val, sizeof(val));
#else
        return -1;
#endif
    }
    return -1;
}

//! Maximum size of ancillary data buffer for recvmsg() pktinfo extraction
constexpr size_t QUIC_CMSG_BUF_SIZE = 128;
// each buffer of an array of them is aligned for a cmsghdr (CMSG_FIRSTHDR())
static_assert(QUIC_CMSG_BUF_SIZE % alignof(struct cmsghdr) == 0,
    "QUIC_CMSG_BUF_SIZE must be a multiple of the alignment of struct cmsghdr");

//! Receive a single UDP datagram with ancillary data (control messages)
/** Wraps recvmsg() to provide both the source address and control message
    data (for IP_PKTINFO extraction). On return, src_addrlen and cmsg_len
    are updated to reflect actual sizes.

    @param fd socket file descriptor
    @param buf buffer for packet data
    @param buflen buffer size
    @param flags recvmsg flags
    @param src_addr [out] source address
    @param src_addrlen [in/out] source address length
    @param cmsg_buf [out] control message buffer
    @param cmsg_len [in/out] control message buffer length
    @return bytes read, or -1 on error (errno set)

    @since %Qore 3.0
*/
inline ssize_t recvQuicPacket(int fd, void* buf, size_t buflen, int flags,
                              struct sockaddr* src_addr, socklen_t* src_addrlen,
                              void* cmsg_buf, size_t* cmsg_len) {
    struct iovec iov;
    iov.iov_base = buf;
    iov.iov_len = buflen;

    struct msghdr msg{};
    msg.msg_name = src_addr;
    msg.msg_namelen = *src_addrlen;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_buf;
    msg.msg_controllen = *cmsg_len;

    ssize_t nread;
    do {
        nread = recvmsg(fd, &msg, flags);
    } while (nread < 0 && errno == EINTR);
    if (nread >= 0) {
        *src_addrlen = msg.msg_namelen;
        *cmsg_len = msg.msg_controllen;
#ifdef DEBUG
        // Count every datagram dequeued from the socket (including 0-byte and truncated MSG_TRUNC datagrams),
        // matching the Linux recvmmsg() batch path.
        qore_quic_test_note_received(fd, src_addr, 1);
#endif
        // Discard truncated datagrams — ngtcp2 would reject a partial QUIC packet anyway.
        // Use EMSGSIZE (not EAGAIN) so callers can distinguish "truncated" from "no data"
        // and continue draining valid subsequent packets from the socket buffer.
        if (msg.msg_flags & MSG_TRUNC) {
            errno = EMSGSIZE;
            return -1;
        }
    }
    return nread;
}

//! Extract the per-packet destination IP from recvmsg() control messages
/** Overwrites only the address field (not port or family) in dest_addr.
    Uses ipi_spec_dst (Linux) or IP_RECVDSTADDR (macOS/FreeBSD) for IPv4,
    and IPV6_PKTINFO for IPv6.

    @param cmsg_buf control message buffer from recvmsg()
    @param cmsg_len control message data length
    @param family address family (AF_INET or AF_INET6)
    @param dest_addr [in/out] destination address — IP overwritten on success
    @return true if address was extracted, false if not found (dest_addr unchanged)

    @since %Qore 3.0
*/
inline bool extractPktinfoAddr(const void* cmsg_buf, size_t cmsg_len,
                               int family, struct sockaddr_storage* dest_addr) {
    // Reconstruct a temporary msghdr to iterate control messages
    struct msghdr msg{};
    msg.msg_control = const_cast<void*>(cmsg_buf);
    msg.msg_controllen = cmsg_len;

    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
#ifdef IP_PKTINFO
        if (family == AF_INET && cmsg->cmsg_level == IPPROTO_IP && cmsg->cmsg_type == IP_PKTINFO) {
            auto* pi = reinterpret_cast<struct in_pktinfo*>(CMSG_DATA(cmsg));
            auto* sin = reinterpret_cast<struct sockaddr_in*>(dest_addr);
            // On macOS a datagram queued before IP_PKTINFO was enabled has no packet info. Later
            // packets can report an unspecified ipi_spec_dst. Keep the bound address in both cases.
            if (pi->ipi_spec_dst.s_addr != INADDR_ANY) {
                sin->sin_addr = pi->ipi_spec_dst;
                return true;
            }
#ifdef __linux__
            // Linux supplies the packet destination even for an already queued datagram. Use it so
            // the Initial and later handshake packets agree even on a wildcard listener.
            if (pi->ipi_addr.s_addr != INADDR_ANY) {
                sin->sin_addr = pi->ipi_addr;
                return true;
            }
#endif
            return false;
        }
#elif defined(IP_RECVDSTADDR)
        if (family == AF_INET && cmsg->cmsg_level == IPPROTO_IP && cmsg->cmsg_type == IP_RECVDSTADDR) {
            auto* in_addr_p = reinterpret_cast<struct in_addr*>(CMSG_DATA(cmsg));
            auto* sin = reinterpret_cast<struct sockaddr_in*>(dest_addr);
            sin->sin_addr = *in_addr_p;
            return true;
        }
#endif
        if (family == AF_INET6 && cmsg->cmsg_level == IPPROTO_IPV6 && cmsg->cmsg_type == IPV6_PKTINFO) {
            auto* pi6 = reinterpret_cast<struct in6_pktinfo*>(CMSG_DATA(cmsg));
            auto* sin6 = reinterpret_cast<struct sockaddr_in6*>(dest_addr);
            sin6->sin6_addr = pi6->ipi6_addr;
            return true;
        }
    }
    return false;
}

//! HTTP/1.x hop-by-hop headers forbidden in HTTP/2 and HTTP/3
/** RFC 9113 Section 8.2.2 (HTTP/2), RFC 9114 Section 4.2 (HTTP/3).
    Shared between Http2Session.cpp and QuicSession.cpp.

    @since %Qore 3.0
*/
inline const std::unordered_set<std::string>& getForbiddenHopByHopHeaders() {
    // never destroyed: code run at exit can still use a connection (qore#8450)
    static const QoreNeverDestroyedLocal<std::unordered_set<std::string>> headers(std::initializer_list<std::string>{
        "connection", "keep-alive", "proxy-connection", "transfer-encoding", "upgrade"
    });
    return headers.get();
}

//! Returns true if a header field (lower-case name) is not sent in an HTTP/2 or HTTP/3 response
/** The hop-by-hop fields of getForbiddenHopByHopHeaders(), and \c te, a field of requests only, whose only valid
    value in HTTP/2 and HTTP/3, \c trailers, has no meaning in a response: a client rejects a message with another
    value as malformed (RFC 9113 section 8.2.2, RFC 9114 section 4.2), which an HTTP/3 client answers by closing the
    connection with all its streams (qoretechnologies/qore#7212)
*/
inline bool isForbiddenResponseHeader(const std::string& lname) {
    return lname == "te" || getForbiddenHopByHopHeaders().count(lname);
}

//! The Connection Attempt Delay of the address family race of a QUIC client connection (RFC 8305 section 5)
/** 250 ms, the value that RFC 8305 recommends: the next connection attempt starts this long after the previous one,
    unless every attempt started has failed before
*/
constexpr int64_t QUIC_HE_CONNECTION_ATTEMPT_DELAY_NS = 250'000'000LL;

//! Returns true if the error of a QUIC client connection attempt means that the attempt never reached a server
/** A send error is one only before the QUIC handshake completed: raised while the HTTP/3 layer is set up after it,
    the server was reached (issue #5944).  Any other error, such as a refusal by the sandbox or a rejected
    certificate, explains the failure better than an error of an attempt that reached no server, so the error of a
    failed connection is the error of the attempt that got furthest.

    @param err the error code
    @param handshake_complete true if the QUIC handshake of the attempt had completed
*/
inline bool quic_is_unreached_error(const char* err, bool handshake_complete) {
    if (!strcmp(err, "QUIC-SEND-ERROR")) {
        return !handshake_complete;
    }
    return !strcmp(err, "QUIC-CONNECT-REFUSED") || !strcmp(err, "QUIC-HANDSHAKE-TIMEOUT");
}

#endif // _QORE_QUICCOMMON_H
