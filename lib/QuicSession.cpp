/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QuicSession.cpp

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

#include <climits>
#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/QoreAbstractLoggerInterface.h>
#include <qore/QoreSSLCertificate.h>
#include <qore/QoreSSLPrivateKey.h>
#include <qore/ScopeGuard.h>

#include "qore/intern/QuicSession.h"
#include "qore/intern/FileStreamIo.h"
#include "qore/intern/HttpClientDrainDebug.h"
#include "qore/WebSocketFrameCodec.h"
#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/HttpFastRoutes.h"

#include <openssl/rand.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include "qore/intern/QoreOpenSSLErrorScope.h"
#include "qore/intern/QoreTlsExporter.h"

#include "qore/intern/QoreDatagramDispatcher.h"
#include "qore/intern/QuicSessionTicketCache.h"
#include "qore/intern/QuicKeepAlive.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/WebSocketStreamFrameState.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/qore_url_authority.h"

#include <unordered_set>
#include <set>
#include <map>
#include <condition_variable>
#include <chrono>
#include <functional>
#include <memory>
#include <poll.h>
#include <arpa/inet.h>
#if defined(DEBUG) && defined(__linux__)
#include <linux/sock_diag.h>
#endif

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>

// Static session ID counter
std::atomic<int64_t> QuicSession::next_session_id_{1};

#ifdef DEBUG
// see qore_quic_test_client_dead_next_migration()
static std::atomic<bool> quic_test_client_dead_next_migration{false};
// see qore_quic_test_client_spare_cid_blocks()
static std::atomic<int64_t> quic_test_client_spare_cid_blocks{0};

void qore_quic_test_client_dead_next_migration(bool on) {
    quic_test_client_dead_next_migration.store(on, std::memory_order_release);
}

bool qore_quic_test_client_drops_sends(const QuicSession& session) {
    return session.testDeadPath();
}

int64_t qore_quic_test_client_spare_cid_blocks() {
    return quic_test_client_spare_cid_blocks.load(std::memory_order_acquire);
}

// see qore_quic_test_server_active_cid_limit(); 0: the default
static std::atomic<int64_t> quic_test_server_active_cid_limit{0};

int64_t qore_quic_test_server_active_cid_limit(int64_t limit) {
    return quic_test_server_active_cid_limit.exchange(limit, std::memory_order_acq_rel);
}

// see qore_quic_test_server_interim_responses(): bits 0-15: the status; 16-31: the number of responses; 32: the last
// one ends the stream; 33: the final response is held; 0: none
static std::atomic<int64_t> quic_test_server_interim_responses{0};

void qore_quic_test_server_interim_responses(uint16_t status, uint16_t count, bool end_stream, bool hold_final) {
    quic_test_server_interim_responses.store(count
        ? (static_cast<int64_t>(hold_final) << 33) | (static_cast<int64_t>(end_stream) << 32)
            | (static_cast<int64_t>(count) << 16) | status : 0,
        std::memory_order_release);
}
#endif

//! Submits the final response on a server stream; the caller holds the lock of the session
/** In a debug build, the interim responses of qore_quic_test_server_interim_responses() are submitted before it

    @return 0 for success or an nghttp3 error code
*/
static int quic_submit_response(nghttp3_conn* conn, int64_t stream_id, const nghttp3_nv* nva, size_t nvlen,
        const nghttp3_data_reader* dr) {
#ifdef DEBUG
    if (int64_t interim = quic_test_server_interim_responses.exchange(0, std::memory_order_acq_rel)) {
        // nghttp3 copies the fields
        std::string status = std::to_string(interim & 0xffff);
        auto make_nv = [](const char* name, const char* value) -> nghttp3_nv {
            return {const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
                const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)), strlen(name), strlen(value),
                NGHTTP3_NV_FLAG_NONE};
        };
        nghttp3_nv interim_nva[] = {make_nv(":status", status.c_str()), make_nv("x-interim", "1")};
        for (int64_t count = (interim >> 16) & 0xffff; count > 0; --count) {
            bool end = count == 1 && ((interim >> 32) & 1);
            // a response without a data reader ends the stream
            int rv = end
                ? nghttp3_conn_submit_response(conn, stream_id, interim_nva, 2, nullptr)
                : nghttp3_conn_submit_info(conn, stream_id, interim_nva, 2);
            if (rv || end) {
                return rv;
            }
        }
        // the final response is held: the stream stays open until the test resets it
        if ((interim >> 33) & 1) {
            return 0;
        }
    }
#endif
    return nghttp3_conn_submit_response(conn, stream_id, nva, nvlen, dr);
}

extern qore_classid_t CID_ASYNCIOCONTROLLER;

// ngtcp2 verbose frame log, gated by QORE_QUIC_NGTCP2_LOG=1.  Wired into
// ngtcp2_settings::log_printf so we see PING tx/rx, ACK, CONNECTION_CLOSE
// codes, etc. — without packet capture.  Compile-time-on so it works in
// Release builds for production triage; one cached env-var read at startup.
static bool quic_ngtcp2_log_enabled() {
    // initialized once, by the first thread that gets here; the others wait for it
    static const bool cached = []() {
        QoreEnvironmentValue v_holder("QORE_QUIC_NGTCP2_LOG");
        const char* v = v_holder.c_str();
        return v && *v && strcmp(v, "0") != 0;
    }();
    return cached;
}

static ngtcp2_duration get_configured_quic_idle_timeout_ns() {
    QoreEnvironmentValue v_holder("QORE_QUIC_IDLE_TIMEOUT_MS");
    const char* v = v_holder.c_str();
    if (!v || !*v) {
        return QuicSession::QUIC_IDLE_TIMEOUT_NS;
    }

    char* end = nullptr;
    errno = 0;
    unsigned long long ms = strtoull(v, &end, 10);
    if (errno || end == v || *end || !ms) {
        qore_async_io_log(QORE_LOG_LEVEL_WARN,
            "ignoring invalid QORE_QUIC_IDLE_TIMEOUT_MS value: %s", v);
        return QuicSession::QUIC_IDLE_TIMEOUT_NS;
    }

    constexpr unsigned long long NS_PER_MS = 1000000ULL;
    if (ms > std::numeric_limits<ngtcp2_duration>::max() / NS_PER_MS) {
        qore_async_io_log(QORE_LOG_LEVEL_WARN,
            "ignoring too-large QORE_QUIC_IDLE_TIMEOUT_MS value: %s", v);
        return QuicSession::QUIC_IDLE_TIMEOUT_NS;
    }
    return static_cast<ngtcp2_duration>(ms * NS_PER_MS);
}

#ifdef DEBUG
// Test-only switch used by HttpServerQuicDeadPeer.qtest to model a third-party
// server which does not originate keep-alive PINGs independently.  It still
// ACKs client PINGs and may make those ACK packets ack-eliciting.  Read on every
// update because the test scopes the environment change to one case in a shared
// test process.
static bool quic_server_keep_alive_disabled_for_test() {
    QoreEnvironmentValue v_holder("QORE_QUIC_TEST_DISABLE_SERVER_KEEPALIVE");
    const char* v = v_holder.c_str();
    return v && *v && strcmp(v, "0") != 0;
}

// Test-only switch: QORE_QUIC_TEST_DISABLE_PMTUD disables ngtcp2's path MTU discovery for the connections created
// while it is set, whose probes are sent one after the other after the handshake, also once a connection has nothing
// in flight; a test that stops a server once nothing is in flight (dbg_quic_wait_all_idle()) sets it, so that no probe
// of either side follows (qore#7452)
static bool quic_test_pmtud_disabled() {
    QoreEnvironmentValue v_holder("QORE_QUIC_TEST_DISABLE_PMTUD");
    const char* v = v_holder.c_str();
    return v && *v && strcmp(v, "0") != 0;
}
#endif

//! The number of ngtcp2 log lines a client connection keeps for the unanswered-request diagnostic
/** From the QORE_QUIC_STALL_TRACE environment variable (0 or unset: none; at most 10000).  Read for every new
    connection so a process can enable it without restarting; the ring costs one formatted line per logged
    ngtcp2 event of the connection, so it is meant for capturing a stall, not for permanent use.
*/
static size_t quic_stall_trace_lines() {
    QoreEnvironmentValue v_holder("QORE_QUIC_STALL_TRACE");
    const char* v = v_holder.c_str();
    if (!v || !*v) {
        return 0;
    }
    long n = strtol(v, nullptr, 10);
    return n <= 0 ? 0 : static_cast<size_t>(n > 10000 ? 10000 : n);
}

static void quic_ngtcp2_log_printf(void* /*user_data*/, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[ngtcp2] ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

// The waiters are kept by the I/O identity hash of their socket, which no other object has while the process runs, and
// not by a reference: a session wakes them with its lock held, on the I/O thread and in callbacks of ngtcp2, where the
// release of the last reference to a reader's object, and with it to the Program of the reader, could run other code or
// wait for it (qore#9817).  A hash whose socket is gone finds no operation, and nothing is woken.
static void quicRegisterSocketWaiter(std::mutex& waiters_mtx, std::unordered_map<std::string, size_t>& waiters,
        const std::string& sock_hash, std::atomic<bool>* has_waiters = nullptr) {
    assert(!sock_hash.empty());
    std::lock_guard<std::mutex> lock(waiters_mtx);
    ++waiters[sock_hash];
    if (has_waiters) {
        has_waiters->store(true, std::memory_order_seq_cst);
    }
}

static void quicUnregisterSocketWaiter(std::mutex& waiters_mtx, std::unordered_map<std::string, size_t>& waiters,
        const std::string& sock_hash, std::atomic<bool>* has_waiters = nullptr) {
    std::lock_guard<std::mutex> lock(waiters_mtx);
    auto it = waiters.find(sock_hash);
    if (it == waiters.end()) {
        return;
    }
    assert(it->second > 0);
    if (!--it->second) {
        waiters.erase(it);
        if (has_waiters && waiters.empty()) {
            has_waiters->store(false, std::memory_order_seq_cst);
        }
    }
}

static void quicWakeSocketWaiters(std::mutex& waiters_mtx,
        const std::unordered_map<std::string, size_t>& waiters) noexcept {
    std::vector<std::string> hashes;
    try {
        std::lock_guard<std::mutex> lock(waiters_mtx);
        hashes.reserve(waiters.size());
        for (const auto& i : waiters) {
            hashes.push_back(i.first);
        }
    } catch (const std::bad_alloc&) {
        // no memory for the list
        qore_http_stream_wake_all_sockets();
        return;
    }
    for (const std::string& hash : hashes) {
        qore_http_stream_wake_socket(hash);
    }
}

// HTTP/3 forbids hop-by-hop headers from HTTP/1.x (RFC 9114 Section 4.2)
static const auto& h3_forbidden_headers = getForbiddenHopByHopHeaders();

// ALPN protocol ID for HTTP/3
static const uint8_t H3_ALPN[] = "\x02h3";
static const size_t H3_ALPN_LEN = sizeof(H3_ALPN) - 1;

// Thread-safe one-time initialization for ngtcp2 OpenSSL crypto backend
static std::once_flag ossl_init_flag;
static void ensureOsslInit() {
    std::call_once(ossl_init_flag, []() { ngtcp2_crypto_ossl_init(); });
}

// ===== Shared Server SSL_CTX =====

SSL_CTX* qore_socket_private::getOrCreateQuicServerSslCtx(QoreSSLCertificate* cert,
                                                            QoreSSLPrivateKey* pk,
                                                            ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(quic_server_ssl_ctx_lock_);

    // Check if already created (under lock)
    if (quic_server_ssl_ctx_) {
        return quic_server_ssl_ctx_;
    }

    assert(cert);
    assert(pk);

    QoreOpenSSLErrorClearer err_clearer;
    SSL_CTX* ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create shared server SSL_CTX");
        return nullptr;
    }

    // Set minimum TLS version to 1.3 (required for QUIC)
    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION);

    // Load the X.509 certificate for the TLS 1.3 handshake
    if (SSL_CTX_use_certificate(ctx, cert->getData()) != 1) {
        SSL_CTX_free(ctx);
        xsink->raiseException("QUIC-SSL-ERROR", "failed to load server certificate into shared SSL_CTX");
        return nullptr;
    }

    // Load the private key for the TLS 1.3 handshake
    EVP_PKEY* pk_data = pk->getData();
    if (!pk_data) {
        SSL_CTX_free(ctx);
        xsink->raiseException("QUIC-SSL-ERROR", "server private key getData() returned null");
        return nullptr;
    }
    if (SSL_CTX_use_PrivateKey(ctx, pk_data) != 1) {
        unsigned long ssl_err = ERR_peek_last_error();
        char errbuf[256];
        ERR_error_string_n(ssl_err, errbuf, sizeof(errbuf));
        SSL_CTX_free(ctx);
        xsink->raiseException("QUIC-SSL-ERROR",
            "failed to load server private key into shared SSL_CTX: %s (EVP_PKEY type=%d)",
            errbuf, EVP_PKEY_base_id(pk_data));
        return nullptr;
    }

    // Verify cert/key match
    if (SSL_CTX_check_private_key(ctx) != 1) {
        SSL_CTX_free(ctx);
        xsink->raiseException("QUIC-SSL-ERROR", "server certificate and private key do not match");
        return nullptr;
    }

    // Set ALPN selection callback for the server
    SSL_CTX_set_alpn_select_cb(ctx,
        [](SSL*, const unsigned char** out, unsigned char* outlen,
           const unsigned char* in, unsigned int inlen, void*) -> int {
            if (SSL_select_next_proto(const_cast<unsigned char**>(out), outlen,
                    H3_ALPN, H3_ALPN_LEN, in, inlen) != OPENSSL_NPN_NEGOTIATED) {
                return SSL_TLSEXT_ERR_NOACK;
            }
            return SSL_TLSEXT_ERR_OK;
        }, nullptr);

    // Enable 0-RTT (early data) for QUIC: RFC 9001 §4.6.1 requires exactly 0xffffffff
    SSL_CTX_set_max_early_data(ctx, 0xffffffff);

    // Issue 2 session tickets per connection to allow concurrent 0-RTT attempts
    SSL_CTX_set_num_tickets(ctx, 2);

    quic_server_ssl_ctx_ = ctx;

    printd(3, "qore_socket_private::getOrCreateQuicServerSslCtx(): created shared server SSL_CTX %p "
        "(max_early_data=0xffffffff, num_tickets=2)\n", ctx);

    return ctx;
}

// ===== Peer Certificate =====

X509* QuicSession::getPeerCertificate() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!ssl_) {
        return nullptr;
    }
    return SSL_get_peer_certificate(ssl_);
}

long QuicSession::verifyPeerCertificate() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!ssl_) {
        return -1;
    }
    std::unique_ptr<X509, decltype(&X509_free)> cert(SSL_get_peer_certificate(ssl_), &X509_free);
    return cert ? SSL_get_verify_result(ssl_) : -1;
}

std::string QuicSession::getCipherName() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!ssl_ || !SSL_is_init_finished(ssl_)) {
        return std::string();
    }
    const char* cipher = SSL_get_cipher_name(ssl_);
    return cipher ? cipher : "";
}

BinaryNode* QuicSession::exportKeyingMaterial(const QoreTlsExporterArgs& args, const char* mname,
        ExceptionSink* xsink) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return qore_tls_export_keying_material(ssl_, args, mname, xsink);
}

std::string QuicSession::getCipherVersion() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!ssl_ || !SSL_is_init_finished(ssl_)) {
        return std::string();
    }
    const char* version = SSL_get_cipher_version(ssl_);
    return version ? version : "";
}

// ===== Timestamp helper =====

#ifdef DEBUG
//! Protects the state of qore_quic_test_hold_client_settings() and qore_quic_test_wait_settings_waiters()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_settings_m_storage;
static std::mutex& quic_test_settings_m = quic_test_settings_m_storage.value;
// a leaf lock: its holder takes no other lock, and the references to sessions that it collects are released after it;
// a test process can fork (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkStdMutex> quic_test_settings_fork_handler(quic_test_settings_m, QFLR_LEAF,
    "quic_test_settings");
//! Signaled when quic_test_settings_waiters changes
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::condition_variable> quic_test_settings_cond_storage;
static std::condition_variable& quic_test_settings_cond = quic_test_settings_cond_storage.value;
//! True while the server's SETTINGS are held back from client sessions
static bool quic_test_hold_settings = false;
//! The client sessions whose SETTINGS are held; a session removes itself in its destructor
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::map<QuicSession*, std::weak_ptr<QuicSession>>> quic_test_held_sessions_storage;
static std::map<QuicSession*, std::weak_ptr<QuicSession>>& quic_test_held_sessions
    = quic_test_held_sessions_storage.value;
//! The number of threads waiting in QuicSession::waitForRemoteSettings()
static int64_t quic_test_settings_waiters = 0;

//! Counts a thread waiting in QuicSession::waitForRemoteSettings() while it exists
class QuicTestSettingsWaiter {
public:
    DLLLOCAL QuicTestSettingsWaiter() {
        {
            std::lock_guard<std::mutex> g(quic_test_settings_m);
            ++quic_test_settings_waiters;
        }
        quic_test_settings_cond.notify_all();
    }

    DLLLOCAL ~QuicTestSettingsWaiter() {
        std::lock_guard<std::mutex> g(quic_test_settings_m);
        --quic_test_settings_waiters;
    }
};

void qore_quic_test_hold_client_settings(bool hold) {
    // the sessions, each with the SETTINGS that it holds (read with quic_test_settings_m held, as they were recorded),
    // are kept alive by the references taken here, which are released after quic_test_settings_m: the last reference
    // of a session can be one of them, and its destructor takes quic_test_settings_m to remove itself
    std::vector<std::pair<std::shared_ptr<QuicSession>, bool>> sessions;
    {
        std::lock_guard<std::mutex> g(quic_test_settings_m);
        // reserved before anything changes: a failed allocation while a reference is held could release the last
        // reference with quic_test_settings_m held, whose destructor takes it
        if (!hold) {
            sessions.reserve(quic_test_held_sessions.size());
        }
        quic_test_hold_settings = hold;
        if (hold) {
            return;
        }
        // a session whose destructor waits for quic_test_settings_m to remove itself is skipped: its reference count
        // is zero, so it cannot be locked
        for (auto& i : quic_test_held_sessions) {
            std::shared_ptr<QuicSession> session = i.second.lock();
            if (session) {
                session->test_settings_held_ = false;
                bool enable_connect = session->test_held_enable_connect_;
                sessions.emplace_back(std::move(session), enable_connect);
            }
        }
        quic_test_held_sessions.clear();
    }
    // record the held SETTINGS as they were received; applyRemoteSettings() takes only settings_wait_lock_
    for (auto& i : sessions) {
        i.first->applyRemoteSettings(i.second);
    }
}

int64_t qore_quic_test_idle_close_held_client_sessions() {
    // the sessions are kept alive by the references taken here; mtx_ is not taken with quic_test_settings_m held, as
    // the SETTINGS callback takes them in the other order
    std::vector<std::shared_ptr<QuicSession>> sessions;
    {
        std::lock_guard<std::mutex> g(quic_test_settings_m);
        // reserved first, as in qore_quic_test_hold_client_settings()
        sessions.reserve(quic_test_held_sessions.size());
        for (auto& i : quic_test_held_sessions) {
            std::shared_ptr<QuicSession> session = i.second.lock();
            if (session) {
                sessions.push_back(std::move(session));
            }
        }
    }
    for (auto& session : sessions) {
        std::lock_guard<QuicSessionMutex> lock(session->mtx_);
        session->closeIdleLocked();
    }
    return static_cast<int64_t>(sessions.size());
}

int64_t qore_quic_test_held_client_settings() {
    std::lock_guard<std::mutex> g(quic_test_settings_m);
    return static_cast<int64_t>(quic_test_held_sessions.size());
}

bool qore_quic_test_wait_settings_waiters(int64_t count, int64_t timeout_ms) {
    std::unique_lock<std::mutex> ul(quic_test_settings_m);
    return quic_test_settings_cond.wait_for(ul, std::chrono::milliseconds(timeout_ms),
        [count] () { return quic_test_settings_waiters >= count; });
}

bool qore_quic_test_wait_held_client_settings(int64_t count, int64_t timeout_ms) {
    std::unique_lock<std::mutex> ul(quic_test_settings_m);
    return quic_test_settings_cond.wait_for(ul, std::chrono::milliseconds(timeout_ms),
        [count] () { return static_cast<int64_t>(quic_test_held_sessions.size()) >= count; });
}

//! The total advance of the QUIC test clock in nanoseconds; see qore_quic_test_advance_clock()
static std::atomic<int64_t> quic_test_clock_offset_ns{0};

//! The QUIC packets processed by client and server connections; see qore_quic_test_packets_received()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_rx_m_storage;
static std::mutex& quic_test_rx_m = quic_test_rx_m_storage.value;
static int64_t quic_test_rx_client = 0;
static int64_t quic_test_rx_server = 0;

//! Counts a packet processed by a connection
static void quic_test_count_rx(bool is_server) {
    std::lock_guard<std::mutex> g(quic_test_rx_m);
    ++(is_server ? quic_test_rx_server : quic_test_rx_client);
}

static bool quic_test_pending_input();
static bool quic_test_undelivered(std::vector<int>& fds);
static bool quic_test_undelivered_locked(std::vector<int>& fds);
static bool quic_test_wait_delivered(int timeout_ms);

//! Set by the first advance of the QUIC test clock: datagrams are counted from then on (see quic_test_undelivered())
static std::atomic<bool> quic_test_clock_used{false};

//! The sends of datagrams that the QUIC connections of the process made since the first advance of the QUIC test
//! clock, never taken back: a pass of qore_quic_test_advance_clock() is quiet only if no datagram was sent in it
static std::atomic<int64_t> quic_test_send_count{0};

//! Serializes the advances of the QUIC test clock: an advance parks the I/O threads of the controller, which one
//! caller at a time does (see AsyncIoControllerPriv::dbgParkIoThreads())
/** It has no fork handler: a process must not fork while an advance runs, or the child finds it locked (and the I/O
    threads of the parent parked), and its own advances wait forever
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_advance_m_storage;
static std::mutex& quic_test_advance_m = quic_test_advance_m_storage.value;

int64_t qore_quic_test_advance_clock(int64_t ms, ExceptionSink* xsink) {
    if (ms < 0) {
        xsink->raiseException("DBG-ARGUMENT-ERROR", "the QUIC test clock only goes forward; got %lld ms",
            (long long)ms);
        return -1;
    }
    std::lock_guard<std::mutex> advance_guard(quic_test_advance_m);
    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(xsink), xsink);
    if (*xsink || !ctl_obj) {
        return -1;
    }
    ReferenceHolder<AsyncIoControllerPriv> ctrl(static_cast<AsyncIoControllerPriv*>(
        ctl_obj->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)), xsink);
    if (*xsink || !ctrl) {
        return -1;
    }
    // the packets already received are processed on the current clock first: a packet processed after the advance
    // would be taken as received now, and an acknowledgement in it would give an RTT sample as large as the advance,
    // which raises the loss detection timers (and the idle timeout, at least 3 PTOs) by as much; the operations of
    // the sockets are woken, and the wait ends when they have run
    // - the operations implemented in Qore (a WebSocketClient's, an HttpServer's) and their onComplete() callbacks
    //   run in worker threads, which waitForProcessing() does not wait for: a pass also waits for them, and then for
    //   the I/O threads again, which register the operations that the callbacks submitted again; without this the
    //   clock advanced while a connection whose operation was between two submissions could not read what it was
    //   sent, so it saw its peer silent, and the connection was closed for its idle timeout
    // - the packets that the processing sends to other connections of the process are received in turn, and an
    //   operation submitted again during a pass reads what it was sent in the next one, so this is repeated until a
    //   pass processes no packet and completes no operation, and no socket of the connections has a packet to read
    //   (the I/O thread of the receiving connection sees a datagram in its socket at its next poll, which no wait
    //   above covers)
    // - a datagram sent to a socket of the process is not always in it when the send returns: macOS delivers
    //   loopback datagrams in its network input thread, which can run after the sender has returned, so a pass is
    //   quiet only when every datagram sent to a socket of the process has been read from it (see
    //   quic_test_undelivered()), and the next pass waits until those still on their way have been read
    quic_test_clock_used.store(true, std::memory_order_release);
    // waits for the I/O threads to process the commands given to them so far; a controller with no running I/O
    // thread has no operation to wait for
    auto wait_io = [&]() -> int {
        if (ctrl->waitForProcessing(30000, xsink)) {
            return 0;
        }
        if (*xsink) {
            return -1;
        }
        if (!ctrl->running()) {
            return 0;
        }
        xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "the I/O threads of the async I/O controller did not process "
            "their commands within 30 seconds; the QUIC test clock was not advanced");
        return -1;
    };
    // the state of the connections is compared from one pass to the next while the I/O threads are parked (see
    // AsyncIoControllerPriv::dbgParkIoThreads()), and the clock is advanced while they are parked: a step of an
    // operation (for a wake, an event or a timer) that ran after the check and before the advance could otherwise
    // send a packet that its peer processes on the new clock (a pass waited for the commands of the I/O threads, which
    // they take before they run the steps that they start, so the steps of the operations that a pass woke ran while
    // the pass checked) (qore#8472)
    struct QuietState {
        int64_t client = -1, server = -1, completed = -1, sent = -1;

        bool operator==(const QuietState& other) const {
            return client == other.client && server == other.server && completed == other.completed
                && sent == other.sent;
        }
    };
    QuietState prev;
    bool quiet = false;
    // false for a pass after one whose workers were busy when the I/O threads were parked: it waits for them without
    // waking the operations again, which would give the workers new steps
    bool wake = true;
    for (int pass = 0; pass < 100 && !quiet; ++pass) {
        int64_t completed;
        if (!ctrl->dbgWaitWorkersIdle(30000, completed)) {
            xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "the worker threads of the async I/O controller did not "
                "become idle within 30 seconds; the QUIC test clock was not advanced");
            return -1;
        }
        if (wake) {
            ctrl->dbgWakeAllSockets();
        }
        wake = true;
        if (wait_io()) {
            return -1;
        }
        if (!ctrl->dbgWaitWorkersIdle(30000, completed)) {
            xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "the worker threads of the async I/O controller did not "
                "become idle within 30 seconds; the QUIC test clock was not advanced");
            return -1;
        }
        if (wait_io()) {
            return -1;
        }
#ifdef DEBUG
        // a test holds the advance here, with the worker threads idle and before the I/O threads are parked
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClockBeforePark);
#endif
        // the steps that the I/O threads started (for the wakes above, for an event or a timer) have run when they
        // are parked
        if (!ctrl->dbgParkIoThreads(30000)) {
            xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "the I/O threads of the async I/O controller did not stop "
                "between two steps within 30 seconds; the QUIC test clock was not advanced");
            return -1;
        }
        // the I/O threads are unparked whatever happens below, once
        struct Unpark {
            AsyncIoControllerPriv* ctrl;
            bool parked = true;

            void unpark() {
                if (parked) {
                    parked = false;
                    ctrl->dbgUnparkIoThreads();
                }
            }

            ~Unpark() {
                unpark();
            }
        } unpark{*ctrl};
#ifdef DEBUG
        // a test holds the advance here, with the I/O threads parked
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClockParked);
#endif
        // a step of an operation implemented in Qore or a callback that the I/O threads gave a worker thread (in
        // Phase 2 of their iteration, which waitForProcessing() does not wait for) is not waited for here: one that
        // waits for the I/O threads (a synchronous QUIC call of a socket, AsyncIoController::waitForProcessing())
        // would wait until they are unparked; the threads are unparked, and the next pass waits for the workers
        // before it parks the threads again, without waking the operations
        if (!ctrl->dbgWaitWorkersIdle(0, completed)) {
            unpark.unpark();
            wake = false;
            continue;
        }
        QuietState now;
        qore_quic_test_packets_received(now.client, now.server);
        now.completed = completed;
        now.sent = quic_test_send_count.load(std::memory_order_acquire);
        std::vector<int> undelivered;
        bool in_flight = quic_test_undelivered(undelivered);
        // quiet: the worker threads are idle; since the threads were last parked, every operation ran again, and no
        // connection processed or sent a packet, and no operation completed; and no datagram is on its way or waits
        // in a socket
        quiet = now == prev && !in_flight && !quic_test_pending_input();
        prev = now;
        if (quiet) {
            int64_t total = quic_test_clock_offset_ns.fetch_add(ms * 1000000LL, std::memory_order_acq_rel)
                + ms * 1000000LL;
            unpark.unpark();
            // the operations of the connections handle the timers that are due on the new clock now
            ctrl->dbgWakeAllSockets();
            return total / 1000000LL;
        }
        // waits until the datagrams that are still on their way have been read by the connections they were sent to;
        // the I/O threads read a datagram when it is in its socket, so the next pass sees what it caused
        unpark.unpark();
        if (in_flight) {
            if (!quic_test_wait_delivered(30000)) {
                xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "datagrams sent to sockets of the process were not "
                    "read within 30 seconds (%s); the QUIC test clock was not advanced",
                    qore_quic_test_describe_undelivered().c_str());
                return -1;
            }
        }
    }
    xsink->raiseException("DBG-QUIC-CLOCK-ERROR", "the connections still processed packets, or the worker threads of "
        "the asynchronous I/O controller were still busy, after 100 passes; the QUIC test clock was not advanced");
    return -1;
}

int64_t qore_quic_test_clock_advance_ms() {
    return quic_test_clock_offset_ns.load(std::memory_order_acquire) / 1000000LL;
}

int64_t qore_quic_test_shift_clock(int64_t ms) {
    return (quic_test_clock_offset_ns.fetch_add(ms * 1000000LL, std::memory_order_acq_rel) + ms * 1000000LL)
        / 1000000LL;
}

void qore_quic_test_packets_received(int64_t& client, int64_t& server) {
    std::lock_guard<std::mutex> g(quic_test_rx_m);
    client = quic_test_rx_client;
    server = quic_test_rx_server;
}

//! The UDP sockets that QUIC connections of the process have received packets on; see qore_quic_test_note_receive_fd()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_fds_m_storage;
static std::mutex& quic_test_fds_m = quic_test_fds_m_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::set<int>> quic_test_fds_storage;
static std::set<int>& quic_test_fds = quic_test_fds_storage.value;

void qore_quic_test_note_receive_fd(int fd) {
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    quic_test_fds.insert(fd);
}

//! The datagrams sent to and received at an address of the process; see quic_test_undelivered()
struct QuicTestAddrCounts {
    int64_t sent = 0;
    int64_t received = 0;
};

//! The datagrams sent to and received at addresses, by address (see quic_test_addr_key()); under quic_test_fds_m
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::map<std::string, QuicTestAddrCounts>> quic_test_addr_counts_storage;
static std::map<std::string, QuicTestAddrCounts>& quic_test_addr_counts = quic_test_addr_counts_storage.value;

//! Signaled when datagrams have been received; see quic_test_wait_delivered()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::condition_variable> quic_test_received_cv_storage;
static std::condition_variable& quic_test_received_cv = quic_test_received_cv_storage.value;

//! The datagrams sent to each address, by "address:port", never forgotten; under quic_test_fds_m
/** See qore_quic_test_datagram_totals(): a test whose peer runs in another process exchanges these totals with it
*/
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::map<std::string, int64_t>> quic_test_sent_to_total_storage;
static std::map<std::string, int64_t>& quic_test_sent_to_total = quic_test_sent_to_total_storage.value;

//! The datagrams received from each address, by "address:port", never forgotten; under quic_test_fds_m
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::map<std::string, int64_t>> quic_test_received_from_total_storage;
static std::map<std::string, int64_t>& quic_test_received_from_total = quic_test_received_from_total_storage.value;

//! Returns "address:port" for an address, with an IPv4-mapped IPv6 address as IPv4; an empty string for another family
static std::string quic_test_addr_str(const struct sockaddr* addr) {
    char buf[INET6_ADDRSTRLEN] = "";
    int port;
    if (addr->sa_family == AF_INET) {
        const struct sockaddr_in* a = reinterpret_cast<const struct sockaddr_in*>(addr);
        inet_ntop(AF_INET, &a->sin_addr, buf, sizeof(buf));
        port = ntohs(a->sin_port);
    } else if (addr->sa_family == AF_INET6) {
        const struct sockaddr_in6* a = reinterpret_cast<const struct sockaddr_in6*>(addr);
        if (IN6_IS_ADDR_V4MAPPED(&a->sin6_addr)) {
            inet_ntop(AF_INET, reinterpret_cast<const char*>(&a->sin6_addr) + 12, buf, sizeof(buf));
        } else {
            inet_ntop(AF_INET6, &a->sin6_addr, buf, sizeof(buf));
        }
        port = ntohs(a->sin6_port);
    } else {
        return std::string();
    }
    QoreStringMaker str("%s:%d", buf, port);
    return str.c_str();
}

//! Returns the key of an address: its family, IP address and port, with an IPv4-mapped IPv6 address as IPv4
static std::string quic_test_addr_key(const struct sockaddr* addr) {
    std::string key;
    if (addr->sa_family == AF_INET) {
        const struct sockaddr_in* a = reinterpret_cast<const struct sockaddr_in*>(addr);
        key.assign("4");
        key.append(reinterpret_cast<const char*>(&a->sin_addr), sizeof(a->sin_addr));
        key.append(reinterpret_cast<const char*>(&a->sin_port), sizeof(a->sin_port));
    } else if (addr->sa_family == AF_INET6) {
        const struct sockaddr_in6* a = reinterpret_cast<const struct sockaddr_in6*>(addr);
        if (IN6_IS_ADDR_V4MAPPED(&a->sin6_addr)) {
            key.assign("4");
            key.append(reinterpret_cast<const char*>(&a->sin6_addr) + 12, 4);
        } else {
            key.assign("6");
            key.append(reinterpret_cast<const char*>(&a->sin6_addr), sizeof(a->sin6_addr));
        }
        key.append(reinterpret_cast<const char*>(&a->sin6_port), sizeof(a->sin6_port));
    }
    return key;
}

//! Adds @p count to the datagrams sent to an address; returns false if the address has no key
/** @param addr the destination address, or nullptr for the peer of the connected socket @p fd
*/
static bool quic_test_add_sent(int fd, const struct sockaddr* addr, int count) {
    struct sockaddr_storage peer;
    if (!addr) {
        // a connected socket sends to its peer
        socklen_t len = sizeof(peer);
        if (getpeername(fd, reinterpret_cast<struct sockaddr*>(&peer), &len)) {
            return false;
        }
        addr = reinterpret_cast<const struct sockaddr*>(&peer);
    }
    std::string key = quic_test_addr_key(addr);
    if (key.empty()) {
        return false;
    }
    std::string str = quic_test_addr_str(addr);
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    quic_test_addr_counts[key].sent += count;
    quic_test_sent_to_total[str] += count;
    if (count < 0) {
        // datagrams taken back: a wait for the datagrams sent to be read can be over
        quic_test_received_cv.notify_all();
    }
    return true;
}

bool qore_quic_test_note_sent(int fd, const struct sockaddr* addr, socklen_t addrlen, int count) {
    assert(count > 0);
    if (!quic_test_clock_used.load(std::memory_order_acquire)) {
        return false;
    }
    quic_test_send_count.fetch_add(count, std::memory_order_acq_rel);
    return quic_test_add_sent(fd, addr, count);
}

void qore_quic_test_take_back_sent(int fd, const struct sockaddr* addr, socklen_t addrlen, int count) noexcept {
    assert(count > 0);
    // not checked against quic_test_clock_used: the datagrams were counted
    try {
        quic_test_add_sent(fd, addr, -count);
    } catch (const std::exception& e) {
        // called by a destructor; the test clock then waits for the datagrams until its timeout and raises an error
        printd(0, "qore_quic_test_take_back_sent(): %s\n", e.what());
    }
}

//! Set while a test hook makes sends fail; see qore_quic_test_set_send_hook()
static std::atomic<bool> quic_test_send_hook_set{false};
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_send_hook_m_storage;
static std::mutex& quic_test_send_hook_m = quic_test_send_hook_m_storage.value;
//! The type of the test hook; see qore_quic_test_set_send_hook()
typedef std::function<int(int, const struct sockaddr*)> quic_test_send_hook_t;
//! The test hook; shared, as a send can call it while it is replaced
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::shared_ptr<const quic_test_send_hook_t>> quic_test_send_hook_storage;
static std::shared_ptr<const quic_test_send_hook_t>& quic_test_send_hook = quic_test_send_hook_storage.value;

int qore_quic_test_send_error(int fd, const struct sockaddr* addr) {
    if (!quic_test_send_hook_set.load(std::memory_order_acquire)) {
        return 0;
    }
    std::shared_ptr<const quic_test_send_hook_t> hook;
    {
        std::lock_guard<std::mutex> g(quic_test_send_hook_m);
        hook = quic_test_send_hook;
    }
    return hook ? (*hook)(fd, addr) : 0;
}

//! See qore_quic_test_set_send_limit_divisor()
static std::atomic<int> quic_test_send_limit_divisor{1};

void qore_quic_test_set_send_limit_divisor(int divisor) {
    quic_test_send_limit_divisor.store(divisor);
}

//! The errors of qore_quic_test_set_server_errors()
static std::atomic<int> quic_test_session_error_port{0};
static std::atomic<int> quic_test_receive_error_port{0};
static std::atomic<int> quic_test_receive_errors{0};
static std::atomic<int> quic_test_receive_errno{0};

//! Returns the port of an address, or -1
static int quic_test_get_port(const struct sockaddr* addr) {
    if (addr && addr->sa_family == AF_INET) {
        return ntohs(reinterpret_cast<const struct sockaddr_in*>(addr)->sin_port);
    }
    if (addr && addr->sa_family == AF_INET6) {
        return ntohs(reinterpret_cast<const struct sockaddr_in6*>(addr)->sin6_port);
    }
    return -1;
}

void qore_quic_test_set_server_errors(int client_port, int server_port, int receives, int err) {
    quic_test_receive_errno.store(err);
    quic_test_receive_errors.store(receives);
    quic_test_receive_error_port.store(server_port);
    quic_test_session_error_port.store(client_port);
}

bool qore_quic_test_session_error(const struct sockaddr* addr) {
    int port = quic_test_session_error_port.load();
    return port && quic_test_get_port(addr) == port
        && quic_test_session_error_port.compare_exchange_strong(port, 0);
}

int qore_quic_test_receive_error(int fd) {
    int port = quic_test_receive_error_port.load();
    if (!port) {
        return 0;
    }
    struct sockaddr_storage local;
    socklen_t len = sizeof(local);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local), &len)
            || quic_test_get_port(reinterpret_cast<const struct sockaddr*>(&local)) != port) {
        return 0;
    }
    int left = quic_test_receive_errors.load();
    while (left > 0) {
        if (quic_test_receive_errors.compare_exchange_weak(left, left - 1)) {
            return quic_test_receive_errno.load();
        }
    }
    return 0;
}

//! Set while the thread sends the datagrams of Socket::flushQuicPendingData(); see QuicTestFlushSending
static thread_local bool quic_test_flush_sending = false;

bool qore_quic_test_flush_sending() {
    return quic_test_flush_sending;
}

QuicTestFlushSending::QuicTestFlushSending() {
    quic_test_flush_sending = true;
}

QuicTestFlushSending::~QuicTestFlushSending() {
    quic_test_flush_sending = false;
}

//! The socket of the QUIC client poll operation whose datagrams the thread sends; see QuicTestClientSending
static thread_local const void* quic_test_client_sending = nullptr;

QuicTestClientSending::QuicTestClientSending(const void* sock) : prev(quic_test_client_sending) {
    quic_test_client_sending = sock;
}

QuicTestClientSending::~QuicTestClientSending() {
    quic_test_client_sending = prev;
}

void qore_quic_test_batch_sent() {
    if (quic_test_client_sending && qore_dbg_quic_client_sent_hold_armed.load(std::memory_order_relaxed)) {
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClientSent, quic_test_client_sending);
    }
}

void qore_quic_test_set_send_hook(std::function<int(int, const struct sockaddr*)> hook) {
    std::shared_ptr<const quic_test_send_hook_t> h;
    if (hook) {
        h = std::make_shared<const quic_test_send_hook_t>(std::move(hook));
    }
    std::lock_guard<std::mutex> g(quic_test_send_hook_m);
    quic_test_send_hook = std::move(h);
    quic_test_send_hook_set.store(static_cast<bool>(quic_test_send_hook), std::memory_order_release);
}

bool qore_quic_test_set_counting(bool on) {
    return quic_test_clock_used.exchange(on, std::memory_order_acq_rel);
}

int64_t qore_quic_test_undelivered_to(const struct sockaddr* addr) {
    std::string key = quic_test_addr_key(addr);
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    auto i = quic_test_addr_counts.find(key);
    return i == quic_test_addr_counts.end() ? 0 : i->second.sent - i->second.received;
}

void qore_quic_test_forget_receive_fd(int fd) {
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    quic_test_fds.erase(fd);
}

bool qore_quic_test_wait_delivered_woken(int timeout_ms, const std::function<void()>& waiting) {
    std::unique_lock<std::mutex> g(quic_test_fds_m);
    std::vector<int> fds;
    if (!quic_test_undelivered_locked(fds)) {
        return true;
    }
    // called with the lock held: what the caller does next to wake this wait cannot happen before it waits
    waiting();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        if (quic_test_received_cv.wait_until(g, deadline) == std::cv_status::timeout) {
            return false;
        }
        fds.clear();
        if (!quic_test_undelivered_locked(fds)) {
            return true;
        }
    }
}

void qore_quic_test_note_received(int fd, const struct sockaddr* src, int count) {
    if (!quic_test_clock_used.load(std::memory_order_acquire)) {
        return;
    }
    struct sockaddr_storage local;
    socklen_t len = sizeof(local);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local), &len)) {
        return;
    }
    std::string key = quic_test_addr_key(reinterpret_cast<const struct sockaddr*>(&local));
    if (key.empty()) {
        return;
    }
    std::string from = quic_test_addr_str(src);
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    quic_test_addr_counts[key].received += count;
    quic_test_received_from_total[from] += count;
    quic_test_received_cv.notify_all();
}

//! Returns true if a datagram sent to a socket of the process has not been read from it yet
/** The sockets of the process are those that QUIC connections have received datagrams on (see
    qore_quic_test_note_receive_fd()); \a fds gets those that are still to receive datagrams sent to them.  The
    datagrams sent to an address that no socket of the process has (one in another process, or a socket that was
    closed) are not waited for, and are forgotten.  Datagrams received beyond those counted as sent (sent before the
    datagrams were counted) are not counted against later ones; a datagram is counted as sent before it is sent (see
    sendQuicPacketsBatch()), so that one that its receiver reads before the sender has returned is not taken for
    one of them, which left a datagram counted as sent and never as read.
*/
static bool quic_test_undelivered_locked(std::vector<int>& fds) {
    // the addresses of the sockets of the process
    std::map<std::string, int> fd_by_key;
    for (int fd : quic_test_fds) {
        struct sockaddr_storage local;
        socklen_t len = sizeof(local);
        if (!getsockname(fd, reinterpret_cast<struct sockaddr*>(&local), &len)) {
            std::string key = quic_test_addr_key(reinterpret_cast<const struct sockaddr*>(&local));
            if (!key.empty()) {
                fd_by_key[key] = fd;
            }
        }
    }
    for (auto i = quic_test_addr_counts.begin(); i != quic_test_addr_counts.end();) {
        auto fi = fd_by_key.find(i->first);
        if (fi == fd_by_key.end()) {
            i = quic_test_addr_counts.erase(i);
            continue;
        }
        if (i->second.received > i->second.sent) {
            i->second.received = i->second.sent;
        } else if (i->second.received < i->second.sent) {
            fds.push_back(fi->second);
        }
        ++i;
    }
    return !fds.empty();
}

static bool quic_test_undelivered(std::vector<int>& fds) {
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    return quic_test_undelivered_locked(fds);
}

//! Reads the kernel drop counter of a UDP socket via SO_MEMINFO (Linux); returns false when unavailable.
/** "drops" counts from the socket's creation, while sent and read are counted only since the QUIC test clock was
    first advanced.
*/
static bool quic_test_socket_drops(int fd, uint32_t& drops) {
#if defined(__linux__) && defined(SO_MEMINFO)
    uint32_t meminfo[SK_MEMINFO_VARS] = {};
    socklen_t mlen = sizeof(meminfo);
    if (!getsockopt(fd, SOL_SOCKET, SO_MEMINFO, meminfo, &mlen)
            && mlen >= static_cast<socklen_t>((SK_MEMINFO_DROPS + 1) * sizeof(uint32_t))) {
        drops = meminfo[SK_MEMINFO_DROPS];
        return true;
    }
    return false;
#else
    (void)fd;
    (void)drops;
    return false;
#endif
}

//! Describes the addresses that datagrams were sent to and not read from, including each socket's drop count
std::string qore_quic_test_describe_undelivered() {
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    std::string desc;
    std::vector<int> fds;
    quic_test_undelivered_locked(fds);
    for (int fd : fds) {
        struct sockaddr_storage local;
        socklen_t len = sizeof(local);
        if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&local), &len)) {
            continue;
        }
        auto i = quic_test_addr_counts.find(quic_test_addr_key(reinterpret_cast<const struct sockaddr*>(&local)));
        if (i == quic_test_addr_counts.end()) {
            continue;
        }
        char addr[INET6_ADDRSTRLEN] = "?";
        int port = 0;
        if (local.ss_family == AF_INET) {
            const struct sockaddr_in* a = reinterpret_cast<const struct sockaddr_in*>(&local);
            inet_ntop(AF_INET, &a->sin_addr, addr, sizeof(addr));
            port = ntohs(a->sin_port);
        } else if (local.ss_family == AF_INET6) {
            const struct sockaddr_in6* a = reinterpret_cast<const struct sockaddr_in6*>(&local);
            inet_ntop(AF_INET6, &a->sin6_addr, addr, sizeof(addr));
            port = ntohs(a->sin6_port);
        }
        if (!desc.empty()) {
            desc += "; ";
        }
        // whether the socket is a client's (connected) and has a datagram that no one has read, as when its
        // connection no longer reads it
        struct sockaddr_storage peer;
        socklen_t peer_len = sizeof(peer);
        bool connected = !getpeername(fd, reinterpret_cast<struct sockaddr*>(&peer), &peer_len);
        struct pollfd pfd = {fd, POLLIN, 0};
        bool pending = ::poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN);
        uint32_t drops = 0;
        if (quic_test_socket_drops(fd, drops)) {
            QoreStringMaker item("%s:%d (fd %d, %s, %s): sent %lld, read %lld, drops %u", addr, port, fd,
                connected ? "connected" : "not connected", pending ? "a datagram waits to be read" : "nothing to read",
                static_cast<long long>(i->second.sent), static_cast<long long>(i->second.received), drops);
            desc += item.c_str();
        } else {
            QoreStringMaker item("%s:%d (fd %d, %s, %s): sent %lld, read %lld, drops unavailable", addr, port, fd,
                connected ? "connected" : "not connected", pending ? "a datagram waits to be read" : "nothing to read",
                static_cast<long long>(i->second.sent), static_cast<long long>(i->second.received));
            desc += item.c_str();
        }
    }
    return desc.empty() ? std::string("no address") : desc;
}

//! Waits until every datagram sent to a socket of the process has been read from it; false on timeout
/** The wait ends when the datagrams have been counted as received (see qore_quic_test_note_received()), not when
    they are in their sockets: the I/O thread of the receiving connection can read one before this function would
    see it in its socket
*/
static bool quic_test_wait_delivered(int timeout_ms) {
    std::unique_lock<std::mutex> g(quic_test_fds_m);
    return quic_test_received_cv.wait_for(g, std::chrono::milliseconds(timeout_ms), []() {
        std::vector<int> fds;
        return !quic_test_undelivered_locked(fds);
    });
}

void qore_quic_test_count_datagrams() {
    quic_test_clock_used.store(true, std::memory_order_release);
}

QoreHashNode* qore_quic_test_datagram_totals() {
    ReferenceHolder<QoreHashNode> sent(new QoreHashNode(bigIntTypeInfo), nullptr);
    ReferenceHolder<QoreHashNode> received(new QoreHashNode(bigIntTypeInfo), nullptr);
    {
        std::lock_guard<std::mutex> g(quic_test_fds_m);
        for (const auto& [addr, n] : quic_test_sent_to_total) {
            sent->setKeyValue(addr.c_str(), n, nullptr);
        }
        for (const auto& [addr, n] : quic_test_received_from_total) {
            received->setKeyValue(addr.c_str(), n, nullptr);
        }
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    h->setKeyValue("sent_to", sent.release(), nullptr);
    h->setKeyValue("received_from", received.release(), nullptr);
    return h.release();
}

bool qore_quic_test_wait_received_from(const char* addr, int64_t count, int timeout_ms) {
    std::unique_lock<std::mutex> g(quic_test_fds_m);
    return quic_test_received_cv.wait_for(g, std::chrono::milliseconds(timeout_ms), [addr, count]() {
        int64_t received = 0;
        if (addr && *addr) {
            auto i = quic_test_received_from_total.find(addr);
            if (i != quic_test_received_from_total.end()) {
                received = i->second;
            }
        } else {
            for (const auto& [a, n] : quic_test_received_from_total) {
                received += n;
            }
        }
        return received >= count;
    });
}

//! Returns true if a UDP socket that QUIC connections of the process receive packets on has a packet to read
/** A number that is no longer a datagram socket (it was closed, or given to another kind of descriptor) is forgotten
*/
static bool quic_test_pending_input() {
    std::lock_guard<std::mutex> g(quic_test_fds_m);
    bool pending = false;
    for (auto i = quic_test_fds.begin(); i != quic_test_fds.end();) {
        int type = 0;
        socklen_t len = sizeof(type);
        if (getsockopt(*i, SOL_SOCKET, SO_TYPE, &type, &len) || type != SOCK_DGRAM) {
            i = quic_test_fds.erase(i);
            continue;
        }
        struct pollfd pfd = {*i, POLLIN, 0};
        if (::poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
            pending = true;
        }
        ++i;
    }
    return pending;
}

#endif

ngtcp2_tstamp QuicSession::timestamp() {
    struct timespec tp;
#if defined(DARWIN) && defined(CLOCK_MONOTONIC_RAW)
    // Darwin's CLOCK_MONOTONIC is not a hardware clock: libc computes it as
    // gettimeofday() - kern.boottime with microsecond resolution, so it follows the wall clock
    // and can step backwards when the calendar clock is set (e.g. a VM guest being resynced).
    // CLOCK_MONOTONIC_RAW is mach_continuous_time(): truly monotonic, nanosecond resolution,
    // and like CLOCK_MONOTONIC it keeps counting while the system sleeps (it is also what
    // libc++ uses for std::chrono::steady_clock on Apple platforms).
    clock_gettime(CLOCK_MONOTONIC_RAW, &tp);
#else
    clock_gettime(CLOCK_MONOTONIC, &tp);
#endif
    ngtcp2_tstamp ts = static_cast<ngtcp2_tstamp>(tp.tv_sec) * NGTCP2_SECONDS
         + static_cast<ngtcp2_tstamp>(tp.tv_nsec);
#ifdef DEBUG
    ts += static_cast<ngtcp2_tstamp>(quic_test_clock_offset_ns.load(std::memory_order_acquire));
#endif
    return ts;
}

ngtcp2_tstamp QuicSession::nowLocked() const {
    ngtcp2_tstamp ts = timestamp();
    // ngtcp2 requires the timestamps passed to one connection to never decrease (it asserts
    // conn->log.last_ts <= ts on every call).  timestamp() is monotonic, but a backwards step
    // of the underlying clock must not abort the process, so never hand the connection a time
    // earlier than the latest one it has seen; the connection's clock then stands still until
    // the real clock catches up.  Callers hold mtx_, so no other thread can advance the
    // connection between this read and the ngtcp2 call that uses it.
    if (conn_) {
        ngtcp2_tstamp last = ngtcp2_conn_get_timestamp(conn_);
        if (ts < last) {
            ts = last;
        }
    }
    return ts;
}

#ifdef DEBUG
// test hook: start new connections this many nanoseconds ahead of timestamp(), which is the
// state a connection is in after the clock has stepped back by that amount
static ngtcp2_tstamp quic_test_clock_step_back_ns() {
    QoreEnvironmentValue ms_holder("QORE_QUIC_TEST_CLOCK_STEP_BACK_MS");
    const char* ms = ms_holder.c_str();
    return ms ? static_cast<ngtcp2_tstamp>(strtoull(ms, nullptr, 10)) * 1000 * 1000 : 0;
}
#endif

// ===== Constructor / Destructor =====

constinit thread_local QuicReleaseScope* QuicReleaseScope::current = nullptr;

QuicSession::QuicSession() : session_id_(next_session_id_.fetch_add(1, std::memory_order_relaxed)) {
    ngtcp2_ccerr_default(&local_ccerr_);
    // conn_ref_ is value-initialized (zero) by the brace initializer in the header
}

//! Tells whether a Queue that was registered for datagrams still exists, without a reference to it
/** The Queue calls its listeners when it is deleted, before its memory is released, and waits here while its size is
    read.  Lock order: the session's datagram mutex, then this one, then the Queue's; the Queue calls its listeners
    without its lock.
*/
class QuicDatagramQueueWatch : public QoreQueueRoomListener {
public:
    DLLLOCAL explicit QuicDatagramQueueWatch(Queue* queue) : queue(queue) {
    }

    //! The Queue has room, or no longer takes values: a deleted Queue has a negative size
    DLLLOCAL void roomAvailable() override {
        std::lock_guard<std::mutex> lg(m);
        if (queue && static_cast<ptrdiff_t>(queue->size()) < 0) {
            queue = nullptr;
        }
    }

    //! Returns true if the Queue still exists
    DLLLOCAL bool exists() const {
        std::lock_guard<std::mutex> lg(m);
        return queue != nullptr;
    }

    //! Returns the number of values in the Queue; 0 for a deleted one
    DLLLOCAL size_t size() const {
        std::lock_guard<std::mutex> lg(m);
        ptrdiff_t rv = queue ? static_cast<ptrdiff_t>(queue->size()) : 0;
        return rv > 0 ? static_cast<size_t>(rv) : 0;
    }

    //! Removes this listener from the Queue
    DLLLOCAL void remove() {
        std::lock_guard<std::mutex> lg(m);
        if (queue) {
            qore_queue_ops(queue).removeRoomListener(this);
            queue = nullptr;
        }
    }

private:
    mutable std::mutex m;
    Queue* queue;
};

QuicSession::~QuicSession() {
#ifdef DEBUG
    // a session that was removed because no handler used it has no running dispatch left (hasHandlerStreams(); #9740)
    assert(!dbg_reaped_ || engine_cancelled_streams_.empty());
    // sessions are recorded for dbg_quic_wait_idle() and dbg_quic_wait_all_idle() (see createServer() and
    // createClient()), which only a debug build has
    qore_dbg_quic_unregister_session(session_id_);
    // the extended-CONNECT buffers are released with the session (issue #5821)
    for (auto& i : connect_stream_data_) {
        qore_dbg_quic_connect_buffered.fetch_sub(static_cast<int64_t>(i.second.size()), std::memory_order_relaxed);
    }
    // the credit deferred for streams still open when the session ends is settled with them (issue #5820)
    for (auto& i : deferred_stream_credit_) {
        qore_dbg_stream_credit_settled(i.second);
    }
    {
        std::lock_guard<std::mutex> g(quic_test_settings_m);
        quic_test_held_sessions.erase(this);
    }
#endif

    // Unregister all CIDs from the dispatcher before destroying the connection
    // (no-op if already done at session-removal time).
    // Lifetime requirement: the dispatcher (owned by qore_socket_private) must outlive
    // all sessions; qore_socket_private destroys sessions (via shared_ptr) before itself.
    unregisterFromDispatcher();

    // Release any remaining half-read body InputStreams so they are not left assigned to
    // the I/O thread after the session is destroyed (qore#8547).
    cleanupStreamInputStreams();

    if (h3_conn_) {
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
    }
    if (conn_) {
        // Clear app_data before freeing SSL to avoid dangling pointer
        if (ssl_) {
            SSL_set_app_data(ssl_, nullptr);
        }
        ngtcp2_conn_del(conn_);
        conn_ = nullptr;
    }
    // Destruction order: conn_ → ossl_ctx_ → ssl_ → ssl_ctx_
    // conn_ owns ngtcp2 state that references the TLS context.
    // ossl_ctx_ holds a non-owning reference to ssl_, so it must be freed
    // while ssl_ is still valid.  ssl_ must be freed before ssl_ctx_
    // (SSL_CTX) per OpenSSL convention.
    if (ossl_ctx_) {
        ngtcp2_crypto_ossl_ctx_del(ossl_ctx_);
        ossl_ctx_ = nullptr;
    }
    if (ssl_) {
        SSL_free(ssl_);
        ssl_ = nullptr;
    }
    if (ssl_ctx_) {
        // Always free: owned contexts have refcount=1, shared contexts were
        // explicitly up-ref'd in setupServerSslCtx() so this drops our reference
        SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
    }
    // Release any remaining Queue references
    if (!connect_stream_queues_.empty()) {
        for (auto& [id, e] : connect_stream_queues_) {
            EndedQuicConsumer ended(mtx_);
            finishConnectQueueLocked(e, ended);
        }
        connect_stream_queues_.clear();
    }
    // Drop frame-state registrations; a frame state releases its Queue
    for (auto& [id, state] : connect_stream_frame_states_) {
        mtx_.releaseUnlocked({nullptr, std::move(state)});
    }
    connect_stream_frame_states_.clear();

    // Release any remaining datagram Queue references registered via registerDatagramQueue(), if markClosed() was not
    // called: it ends and releases the registrations.  The Queues that are left get no listener of this session
    for (auto& [queue, dq] : datagram_queue_info_) {
        dq.watch->remove();
    }
    datagram_queue_info_.clear();
    for (auto& [id, r] : datagram_qqueues_) {
        mtx_.releaseUnlocked({r.queue, nullptr});
    }
    datagram_qqueues_.clear();
}

void QuicSession::unregisterFromDispatcher() {
    // mtx_ serializes this against in-flight packet processing: the ngtcp2 CID
    // callbacks (getNewConnectionIdCallback / removeConnectionIdCallback) run
    // under mtx_ and null-check dispatcher_, so once dispatcher_ is cleared
    // below no callback can re-register a CID for this session.
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!dispatcher_) {
        return;
    }
    if (conn_) {
        try {
            size_t num_scids = ngtcp2_conn_get_scid(conn_, nullptr);
            if (num_scids > 0) {
                std::vector<ngtcp2_cid> cids(num_scids);
                ngtcp2_conn_get_scid(conn_, cids.data());
                for (const auto& cid : cids) {
                    std::string cid_str(reinterpret_cast<const char*>(cid.data), cid.datalen);
                    dispatcher_->unregisterConnectionId(cid_str);
                }
            }
            // Explicitly unregister the client's original DCID (ODCID) —
            // ngtcp2_conn_get_scid() only returns active server CIDs, not the
            // ODCID registered during handshake.  Without this, the stale ODCID
            // stays in the dispatcher and can misroute reconnection packets from
            // the same client.
            if (!odcid_registered_.empty()) {
                dispatcher_->unregisterConnectionId(odcid_registered_);
            }
        } catch (...) {
            // Guard against std::bad_alloc from vector allocation;
            // stale entries only cost a dispatch miss (IDs are never dangling)
        }
    }
    dispatcher_ = nullptr;
}

// ===== Factory Methods =====

std::shared_ptr<QuicSession> QuicSession::createClient(
    qore_socket_private* sock, ExceptionSink* xsink,
    const char* host, uint16_t port,
    const struct sockaddr* local_addr, socklen_t local_addrlen,
    const struct sockaddr* remote_addr, socklen_t remote_addrlen,
    int ssl_verify_mode, bool enable_0rtt,
    QoreSSLCertificate* client_cert, QoreSSLPrivateKey* client_pk) {
    assert(local_addr);
    assert(remote_addr);

    ensureOsslInit();

    auto session = std::shared_ptr<QuicSession>(new QuicSession());
    if (session->initClient(sock, xsink, host, port,
                            local_addr, local_addrlen,
                            remote_addr, remote_addrlen,
                            ssl_verify_mode, enable_0rtt,
                            client_cert, client_pk) != 0) {
        return nullptr;
    }
    // Clear the temporary socket pointer; it was only needed during init
    session->clearSockPtr();
#ifdef DEBUG
    // dbg_quic_wait_all_idle() waits for client sessions too (qore#7452), which only a debug build has
    qore_dbg_quic_register_session(session);
#endif
    return session;
}

// --- the stateless resets of a QUIC server listener (qore#6931) ---

//! the salt and the label of the HKDF that derives the static key of a listener's stateless resets from its private
//! key: a label of their own, so that the key is used for nothing else
static const char quic_sr_hkdf_salt[] = "qore QUIC stateless reset key salt v1";
static const char quic_sr_hkdf_info[] = "qore QUIC stateless reset key v1";

//! Derives the static key of the stateless resets of a listener from its private key (RFC 9000 section 10.3.2)
/** HKDF-SHA256 with the DER encoding of the private key as its input key material, under a salt and a label of its
    own: the same private key gives the same key in any process, and the key reveals nothing of the private key

    @return true if the key was derived
*/
static int quic_rand_bytes(unsigned char* buf, int num) {
    QoreOpenSSLErrorScope err_scope;
    return RAND_bytes(buf, num);
}

static bool quic_derive_stateless_reset_key(EVP_PKEY* pkey, uint8_t* out, size_t outlen) {
    QoreOpenSSLErrorScope err_scope;
    unsigned char* der = nullptr;
    int derlen = i2d_PrivateKey(pkey, &der);
    if (derlen <= 0 || !der) {
        return false;
    }
    ON_BLOCK_EXIT([der, derlen] { OPENSSL_clear_free(der, static_cast<size_t>(derlen)); });
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
    if (!ctx) {
        return false;
    }
    ON_BLOCK_EXIT([ctx] { EVP_PKEY_CTX_free(ctx); });
    size_t len = outlen;
    return EVP_PKEY_derive_init(ctx) > 0
        && EVP_PKEY_CTX_set_hkdf_md(ctx, EVP_sha256()) > 0
        && EVP_PKEY_CTX_set1_hkdf_salt(ctx, reinterpret_cast<const unsigned char*>(quic_sr_hkdf_salt),
            static_cast<int>(sizeof(quic_sr_hkdf_salt) - 1)) > 0
        && EVP_PKEY_CTX_set1_hkdf_key(ctx, der, derlen) > 0
        && EVP_PKEY_CTX_add1_hkdf_info(ctx, reinterpret_cast<const unsigned char*>(quic_sr_hkdf_info),
            static_cast<int>(sizeof(quic_sr_hkdf_info) - 1)) > 0
        && EVP_PKEY_derive(ctx, out, &len) > 0
        && len == outlen;
}

bool QoreDatagramDispatcher::ensureStatelessResetKey(QoreSSLPrivateKey* pk) {
    if (sr_key_set.load(std::memory_order_acquire)) {
        return true;
    }
    AutoLocker al(lock);
    if (sr_key_set.load(std::memory_order_relaxed)) {
        return true;
    }
    if (sr_key_failed || !pk || !pk->getData()) {
        return false;
    }
    if (!quic_derive_stateless_reset_key(pk->getData(), sr_key, sizeof(sr_key))) {
        OPENSSL_cleanse(sr_key, sizeof(sr_key));
        sr_key_failed = true;
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: the static key of the listener's stateless resets could not "
            "be derived from its private key; its connections get random stateless reset tokens, and it sends no "
            "stateless reset");
        return false;
    }
    sr_key_set.store(true, std::memory_order_release);
    return true;
}

bool QoreDatagramDispatcher::makeStatelessResetToken(const uint8_t* cid, size_t cidlen, uint8_t* token) const {
    if (!sr_key_set.load(std::memory_order_acquire) || !cidlen || cidlen > NGTCP2_MAX_CIDLEN) {
        return false;
    }
    ngtcp2_cid c;
    ngtcp2_cid_init(&c, cid, cidlen);
    return !ngtcp2_crypto_generate_stateless_reset_token(token, sr_key, sizeof(sr_key), &c);
}

size_t QoreDatagramDispatcher::makeStatelessReset(const uint8_t* pkt, size_t pktlen, uint8_t* out, size_t outlen,
        uint64_t now_ns) {
    // a long-header packet is not answered: its connection is not established (an Initial makes a new one)
    if (!pktlen || (pkt[0] & 0x80) || !sr_key_set.load(std::memory_order_acquire)) {
        return 0;
    }
    size_t randlen = statelessResetRandLen(pktlen);
    if (!randlen || outlen < randlen + NGTCP2_STATELESS_RESET_TOKENLEN) {
        return 0;
    }
    // the rate limit: one more reset each StatelessResetRefillNs, up to the burst
    {
        AutoLocker al(lock);
        if (!sr_last_refill_ns || now_ns < sr_last_refill_ns) {
            sr_last_refill_ns = now_ns;
        } else if (sr_bucket < StatelessResetBurst) {
            uint64_t refills = (now_ns - sr_last_refill_ns) / StatelessResetRefillNs;
            if (refills) {
                sr_bucket = refills >= (uint64_t)(StatelessResetBurst - sr_bucket)
                    ? StatelessResetBurst : sr_bucket + static_cast<int>(refills);
                sr_last_refill_ns += refills * StatelessResetRefillNs;
            }
        } else {
            sr_last_refill_ns = now_ns;
        }
        if (!sr_bucket) {
            return 0;
        }
        --sr_bucket;
    }
    // the DCID follows the first byte; the server issued it, with its length
    uint8_t token[NGTCP2_STATELESS_RESET_TOKENLEN];
    if (!makeStatelessResetToken(pkt + 1, ServerCidLen, token)) {
        return 0;
    }
    uint8_t rand[StatelessResetMaxRandLen];
    if (quic_rand_bytes(rand, static_cast<int>(randlen)) != 1) {
        return 0;
    }
    ngtcp2_ssize n = ngtcp2_pkt_write_stateless_reset(out, outlen, token, rand, randlen);
    return n > 0 && static_cast<size_t>(n) < pktlen ? static_cast<size_t>(n) : 0;
}

//! Process-wide secret for Retry tokens; tokens are only valid in the process that issued them
static const uint8_t* quic_retry_secret(size_t& len) {
    static uint8_t secret[32];
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, [] {
        ok = quic_rand_bytes(secret, sizeof(secret)) == 1;
    });
    len = sizeof(secret);
    return ok ? secret : nullptr;
}

void qore_quic_init_once() {
    // the one-time initializations run when the library is initialized, so that a child process created with fork()
    // cannot inherit one in progress in another thread (see QoreForkHandlers.h)
    ensureOsslInit();
    size_t len;
    quic_retry_secret(len);
    QuicSessionTicketCache::instance();
}

ssize_t QuicSession::writeRetry(uint8_t* buf, size_t buflen, const ngtcp2_pkt_hd& hd,
        const struct sockaddr* remote_addr, socklen_t remote_addrlen) {
    size_t secretlen;
    const uint8_t* secret = quic_retry_secret(secretlen);
    if (!secret) {
        return -1;
    }
    ngtcp2_cid scid;
    scid.datalen = NGTCP2_MAX_CIDLEN;
    if (quic_rand_bytes(scid.data, static_cast<int>(scid.datalen)) != 1) {
        return -1;
    }
    uint8_t token[NGTCP2_CRYPTO_MAX_RETRY_TOKENLEN2];
    ngtcp2_ssize tokenlen = ngtcp2_crypto_generate_retry_token2(token, secret, secretlen, hd.version,
        reinterpret_cast<const ngtcp2_sockaddr*>(remote_addr), static_cast<ngtcp2_socklen>(remote_addrlen),
        &scid, &hd.dcid, timestamp());
    if (tokenlen < 0) {
        return -1;
    }
    ngtcp2_ssize nwrite = ngtcp2_crypto_write_retry(buf, buflen, hd.version, &hd.scid, &scid, &hd.dcid,
        token, static_cast<size_t>(tokenlen));
    return nwrite < 0 ? -1 : static_cast<ssize_t>(nwrite);
}

bool QuicSession::verifyRetryToken(const ngtcp2_pkt_hd& hd, const struct sockaddr* remote_addr,
        socklen_t remote_addrlen, ngtcp2_cid& odcid) {
    size_t secretlen;
    const uint8_t* secret = quic_retry_secret(secretlen);
    if (!secret || !hd.tokenlen || hd.token[0] != NGTCP2_CRYPTO_TOKEN_MAGIC_RETRY2) {
        return false;
    }
    return ngtcp2_crypto_verify_retry_token2(&odcid, hd.token, hd.tokenlen, secret, secretlen, hd.version,
        reinterpret_cast<const ngtcp2_sockaddr*>(remote_addr), static_cast<ngtcp2_socklen>(remote_addrlen),
        &hd.dcid, RETRY_TOKEN_TIMEOUT_NS, timestamp()) == 0;
}

void QuicSession::traceRingPrintf(void* user_data, const char* fmt, ...) {
    // called by ngtcp2 inside ngtcp2_conn_* calls, which run under mtx_
    auto* session = static_cast<QuicSession*>(user_data);
    if (!session || session->trace_ring_.empty()) {
        return;
    }
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    session->trace_ring_[session->trace_pos_] = buf;
    session->trace_pos_ = (session->trace_pos_ + 1) % session->trace_ring_.size();
    ++session->trace_count_;
}

std::shared_ptr<QuicSession> QuicSession::createServer(
    qore_socket_private* sock, ExceptionSink* xsink,
    const ngtcp2_pkt_hd* initial_hdr,
    QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
    const struct sockaddr* local_addr, socklen_t local_addrlen,
    const struct sockaddr* remote_addr, socklen_t remote_addrlen,
    QoreDatagramDispatcher* dispatcher,
    SSL_CTX* shared_ssl_ctx,
    int ssl_verify_mode,
    bool ssl_accept_all_certs,
    const ngtcp2_cid* retry_odcid) {
    assert(cert);
    assert(pk);
    assert(local_addr);
    assert(remote_addr);

    ensureOsslInit();

    auto session = std::shared_ptr<QuicSession>(new QuicSession());
    if (session->initServer(sock, xsink, initial_hdr, cert, pk,
                            local_addr, local_addrlen,
                            remote_addr, remote_addrlen,
                            dispatcher, shared_ssl_ctx,
                            ssl_verify_mode, ssl_accept_all_certs, retry_odcid) != 0) {
        return nullptr;
    }
    // whether the session advertises extended CONNECT (RFC 9220); setupHttp3() runs after the session is created
    session->enable_connect_protocol_ = sock->h3_enable_connect_protocol.load(std::memory_order_acquire);
    session->setMaxHeaderListSize(sock->getMaxHeaderSize());
    // Clear the temporary socket pointer; it was only needed during init
    session->clearSockPtr();
#ifdef DEBUG
    // a handler of a request of the session can find it by its ID with dbg_quic_wait_idle() (issue #7354), which only
    // a debug build has
    qore_dbg_quic_register_session(session);
#endif
    return session;
}

int QuicSession::checkExtendedConnectAllowed(ExceptionSink* xsink) const {
    if (!remote_settings_received_.load(std::memory_order_acquire)) {
        // the HTTP clients wait for the SETTINGS before they submit an extended CONNECT (see
        // Http3ClientPollOperationPriv::waitForExtendedConnectSettings()); a request gets here when it was made on the
        // I/O thread, which cannot wait, or directly on a QUIC socket (see Socket::waitForQuicSettings())
        xsink->raiseException("HTTP3-EXTENDED-CONNECT-ERROR", "cannot send an extended CONNECT request (RFC 9220): "
            "the server's HTTP/3 SETTINGS have not been received yet, so it is not known whether the server supports "
            "it");
        return -1;
    }
    // a definitive answer of the server, with an error code of its own, which callers do not retry on a fresh
    // connection (issue #5678)
    if (!remote_enable_connect_protocol_.load(std::memory_order_acquire)) {
        xsink->raiseException("HTTP3-EXTENDED-CONNECT-UNSUPPORTED", "server does not support extended CONNECT "
            "protocol (RFC 9220); SETTINGS_ENABLE_CONNECT_PROTOCOL was not advertised");
        return -1;
    }
    return 0;
}

void QuicSession::onRemoteSettings(bool enable_connect_protocol) {
#ifdef DEBUG
    if (!is_server_) {
        std::lock_guard<std::mutex> g(quic_test_settings_m);
        if (quic_test_hold_settings) {
            test_settings_held_ = true;
            test_held_enable_connect_ = enable_connect_protocol;
            quic_test_held_sessions[this] = weak_from_this();
            // a test waits for the session to be recorded (qore_quic_test_wait_held_client_settings())
            quic_test_settings_cond.notify_all();
            return;
        }
    }
#endif
    applyRemoteSettings(enable_connect_protocol);
}

void QuicSession::applyRemoteSettings(bool enable_connect_protocol) {
    // the setting before the flag: a thread that sees the SETTINGS received sees what they advertised
    if (enable_connect_protocol) {
        remote_enable_connect_protocol_.store(true, std::memory_order_release);
    }
    remote_settings_received_.store(true, std::memory_order_release);
    wakeSettingsWaiters();
}

void QuicSession::wakeSettingsWaiters() {
    AutoLocker al(settings_wait_lock_);
    ++settings_wait_gen_;
    settings_wait_cond_.broadcast();
}

const char* QuicSession::raiseSettingsWaitCloseError(ExceptionSink* xsink) const {
    switch (getCloseReason()) {
        case CloseReason::Idle:
            xsink->raiseException("HTTP3-IDLE-CLOSE", "QUIC connection closed by its idle timer before the "
                "server's HTTP/3 SETTINGS were received; the request was not sent");
            return "HTTP3-IDLE-CLOSE";
        case CloseReason::Unresponsive:
            xsink->raiseException("HTTP3-PEER-UNRESPONSIVE", "QUIC connection closed: the server did not "
                "acknowledge a request before its HTTP/3 SETTINGS were received; the request was not sent");
            return "HTTP3-PEER-UNRESPONSIVE";
        case CloseReason::PeerClose:
            // the peer's error tells a refused client certificate (a TLS alert) from other closes (qore#8896)
            xsink->raiseExceptionArg("HTTP3-PEER-CLOSE", getPeerTlsAlertArg(), "QUIC connection closed by the "
                "server before its HTTP/3 SETTINGS were received (%s); the request was not sent",
                describeCloseError().c_str());
            return "HTTP3-PEER-CLOSE";
        case CloseReason::StatelessReset:
            xsink->raiseException("HTTP3-STATELESS-RESET", "QUIC connection reset by the server (stateless reset): "
                "it has no state for the connection (ex: it restarted); the request was not sent");
            return "HTTP3-STATELESS-RESET";
        default:
            // closed locally, or the session was released from its waiters (its client operation was closed, or the
            // socket dropped it)
            xsink->raiseException("HTTP3-LOCAL-CLOSE", "QUIC connection closed locally before the server's HTTP/3 "
                "SETTINGS were received; the request was not sent");
            return "HTTP3-LOCAL-CLOSE";
    }
}

void QuicSession::releaseSettingsWaiters() {
    settings_wait_released_.store(true, std::memory_order_release);
    wakeSettingsWaiters();
}

QuicSession::SettingsWait QuicSession::waitForRemoteSettings(int64_t timeout_ms, ExceptionSink* xsink) {
    const bool has_deadline = timeout_ms >= 0;
    // on the monotonic clock, so a wall-clock step does not change it, and not restarted by a wakeup
    const int64 deadline_us = has_deadline ? q_clock_getmicros_monotonic() + timeout_ms * 1000 : 0;
#ifdef DEBUG
    std::unique_ptr<QuicTestSettingsWaiter> test_waiter;
#endif
    while (true) {
        // the generation is read before the state is checked, so a change after the check ends the wait below
        uint64_t gen;
        {
            AutoLocker al(settings_wait_lock_);
            gen = settings_wait_gen_;
        }
        if (remote_settings_received_.load(std::memory_order_acquire)) {
            return SettingsWait::Received;
        }
        // isClosed() takes mtx_, so not with settings_wait_lock_ held: wakeSettingsWaiters() is called with mtx_ held
        if (settings_wait_released_.load(std::memory_order_acquire) || isClosed()) {
            return SettingsWait::Closed;
        }
#ifdef DEBUG
        if (!test_waiter) {
            test_waiter.reset(new QuicTestSettingsWaiter);
        }
#endif
        bool deadline_reached = false;
        {
            AutoLocker al(settings_wait_lock_);
            while (settings_wait_gen_ == gen) {
                int64 wait_ms = -1;
                if (has_deadline) {
                    int64 remaining_us = deadline_us - q_clock_getmicros_monotonic();
                    if (remaining_us <= 0) {
                        deadline_reached = true;
                        break;
                    }
                    // round up, so the wait never ends before the deadline
                    wait_ms = (remaining_us + 999) / 1000;
                }
                // a cancelled thread or an interrupted Program ends the wait (THREAD-CANCELLED, PROGRAM-INTERRUPTED)
                if (settings_wait_cond_.waitWithInterrupt(settings_wait_lock_, wait_ms, xsink)
                        == QORE_COND_RESULT_INTERRUPTED) {
                    return SettingsWait::Interrupted;
                }
            }
        }
        if (deadline_reached) {
            // what happened until the deadline wins over the timeout: the SETTINGS, then a close
            if (remote_settings_received_.load(std::memory_order_acquire)) {
                return SettingsWait::Received;
            }
            if (settings_wait_released_.load(std::memory_order_acquire) || isClosed()) {
                return SettingsWait::Closed;
            }
            return SettingsWait::Timeout;
        }
    }
}

// ===== SSL Context Setup =====

// Verify callback for a client with ssl_accept_all_certs=true: accepts any server certificate, as with a TLS
// connection over TCP
static int quic_client_accept_all_verify_cb(int preverify_ok, X509_STORE_CTX* ctx) {
    return 1;
}

//! Appends the hexadecimal SHA-256 digest of the given bytes to a string; returns false if it cannot be computed
static bool quic_append_sha256_hex(std::string& str, const unsigned char* data, size_t len) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int md_len = 0;
    if (!EVP_Digest(data, len, md, &md_len, EVP_sha256(), nullptr)) {
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    for (unsigned int i = 0; i < md_len; ++i) {
        str += hex[md[i] >> 4];
        str += hex[md[i] & 0xf];
    }
    return true;
}

//! Returns the key of the session tickets of a client: the origin and the trust configuration of the client
/** @param pinned_der the DER bytes of the certificate pinned for the connection, if any: a resumed session is not
    verified again, so a session of a connection with one pin (or without a pin) must never be resumed by a connection
    with another pin (qore#8723)
*/
static std::string quic_ticket_cache_key(const char* host, uint16_t port, int ssl_verify_mode,
        const qore_socket_private* sock, QoreSSLCertificate* client_cert, const std::string& pinned_der) {
    std::string key = std::string(host) + ":" + std::to_string(port) + "|v" + std::to_string(ssl_verify_mode);
    if (!pinned_der.empty()) {
        QoreOpenSSLErrorScope err_scope;
        std::string digest;
        if (quic_append_sha256_hex(digest, reinterpret_cast<const unsigned char*>(pinned_der.data()),
                pinned_der.size())) {
            key += "|k" + digest;
        } else {
            // without a digest, the pin itself identifies the connection: the key has the DER bytes of the pin, which
            // are as exact as the digest; they are given with their length, so that no bytes of the certificate can
            // be taken for the fields that follow (a ticket is then resumed only by a connection with the same pin
            // and the same other settings, as with the digest), and they are not secret: the certificate is the one
            // that the server presents to every client
            key += "|K" + std::to_string(pinned_der.size()) + ":" + pinned_der;
        }
    }
    if (sock) {
        key += sock->ssl_accept_all_certs ? "|a1" : "|a0";
        // the fields that can hold any text are given with their lengths, so that no value can be taken for another
        // field (qoretechnologies/qore#7248)
        key += "|f" + std::to_string(sock->ssl_ca_file.size()) + ":" + sock->ssl_ca_file
            + "|p" + std::to_string(sock->ssl_ca_path.size()) + ":" + sock->ssl_ca_path;
        // a session resumed under other trust anchors would skip their verification (qoretechnologies/qore#7248)
        if (sock->getEffectiveTrustStore()) {
            key += "|t" + sock->getEffectiveTrustStore()->getId();
        }
    }
    // the client identity is part of the session
    if (client_cert && client_cert->getData()) {
        QoreOpenSSLErrorScope err_scope;
        unsigned char md[EVP_MAX_MD_SIZE];
        unsigned int md_len = 0;
        if (X509_digest(client_cert->getData(), EVP_sha256(), md, &md_len)) {
            static const char hex[] = "0123456789abcdef";
            key += "|c";
            for (unsigned int i = 0; i < md_len; ++i) {
                key += hex[md[i] >> 4];
                key += hex[md[i] & 0xf];
            }
        }
    }
    return key;
}

int QuicSession::setupClientSslCtx(const char* host, int ssl_verify_mode, ExceptionSink* xsink,
                                    QoreSSLCertificate* client_cert, QoreSSLPrivateKey* client_pk) {
    QoreOpenSSLErrorClearer err_clearer;
    ssl_ctx_ = SSL_CTX_new(TLS_client_method());
    if (!ssl_ctx_) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create SSL_CTX");
        return -1;
    }

    // Set minimum TLS version to 1.3 (required for QUIC)
    SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION);
    SSL_CTX_set_max_proto_version(ssl_ctx_, TLS1_3_VERSION);

    // the trust configuration of the socket, as with a TLS connection over TCP (see SSLSocketHelper::setVerifyMode())
    bool accept_all = sock_ && sock_->ssl_accept_all_certs;
    // a pinned certificate replaces the verification of the certificate chain and of the host name, whatever the
    // verification settings of the socket and the process-wide TLS verification mode (qore#8723)
    bool pinned = sock_ && sock_->hasSslPinnedCert();
    if (pinned) {
        assert(ssl_verify_mode == SSL_VERIFY_PEER);
        pinned_cert_der_ = sock_->ssl_pinned_cert_der;
        SSL_CTX_set_cert_verify_callback(ssl_ctx_, pinnedCertVerifyCallback, this);
    } else if (sock_ && sock_->getEffectiveTrustStore()) {
        // an in-memory trust store: the session's own SSL_CTX takes a reference on the shared, immutable store; no
        // file is read and the environment is not consulted (qoretechnologies/qore#7248)
        SSL_CTX_set1_cert_store(ssl_ctx_, sock_->getEffectiveTrustStore()->getStore());
    } else if (sock_ && (!sock_->ssl_ca_file.empty() || !sock_->ssl_ca_path.empty())) {
        // the configured CA certificates are trusted instead of the default CAs
        if (!SSL_CTX_load_verify_locations(ssl_ctx_,
                sock_->ssl_ca_file.empty() ? nullptr : sock_->ssl_ca_file.c_str(),
                sock_->ssl_ca_path.empty() ? nullptr : sock_->ssl_ca_path.c_str())) {
            unsigned long err = ERR_get_error();
            char buf[256];
            ERR_error_string_n(err, buf, sizeof(buf));
            // the locations are not given, as for a TLS connection over TCP (see SSLSocketHelper::applyVerifyMode()):
            // the error of the TLS library tells why they cannot be loaded, and a location can be a path of the
            // system that a caller may not see (qore#8969)
            xsink->raiseException("QUIC-SSL-ERROR", "cannot load the CA certificates of the CA file or directory: "
                "SSL_CTX_load_verify_locations(): %s", buf);
            return -1;
        }
    } else {
        // Load system default CA certificates; OpenSSL reads the SSL_CERT_FILE and SSL_CERT_DIR environment
        // variables
        QoreEnvironmentReadLock env_lock;
        SSL_CTX_set_default_verify_paths(ssl_ctx_);
    }

    // Enable certificate verification if requested; with accept_all_certs, any certificate is accepted; with a pinned
    // certificate, the handshake fails if the certificate of the server is not the pinned one
    if (pinned) {
        SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_PEER, nullptr);
    } else {
        SSL_CTX_set_verify(ssl_ctx_, ssl_verify_mode,
            accept_all ? quic_client_accept_all_verify_cb : peerVerifyCallback);
    }

    // Load client certificate and private key for mTLS (mutual TLS)
    if (client_cert && client_pk) {
        if (SSL_CTX_use_certificate(ssl_ctx_, client_cert->getData()) != 1) {
            xsink->raiseException("QUIC-SSL-ERROR", "failed to load client certificate into SSL_CTX");
            return -1;
        }
        EVP_PKEY* pk_data = client_pk->getData();
        if (!pk_data) {
            xsink->raiseException("QUIC-SSL-ERROR", "client private key getData() returned null");
            return -1;
        }
        if (SSL_CTX_use_PrivateKey(ssl_ctx_, pk_data) != 1) {
            xsink->raiseException("QUIC-SSL-ERROR", "failed to load client private key into SSL_CTX");
            return -1;
        }
        if (SSL_CTX_check_private_key(ssl_ctx_) != 1) {
            xsink->raiseException("QUIC-SSL-ERROR", "client certificate and private key do not match");
            return -1;
        }
        printd(3, "QuicSession::setupClientSslCtx(): client certificate loaded for mTLS\n");
    }

    // Enable session caching for 0-RTT ticket capture
    // NO_INTERNAL_STORE: we manage our own cache (QuicSessionTicketCache)
    SSL_CTX_set_session_cache_mode(ssl_ctx_,
        SSL_SESS_CACHE_CLIENT | SSL_SESS_CACHE_NO_INTERNAL_STORE);
    SSL_CTX_sess_set_new_cb(ssl_ctx_, newSessionTicketCallback);

    // Create SSL connection
    ssl_ = SSL_new(ssl_ctx_);
    if (!ssl_) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create SSL object");
        return -1;
    }

    // Configure for QUIC client
    if (ngtcp2_crypto_ossl_configure_client_session(ssl_) != 0) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to configure client SSL session for QUIC");
        return -1;
    }

    SSL_set_connect_state(ssl_);

    // a verified certificate must also be valid for the host connected to, otherwise any valid certificate is
    // accepted, whatever host it was issued for
    // (a pinned certificate is accepted for any host name: no host name is set then)
    if (ssl_verify_mode != SSL_VERIFY_NONE && !accept_all && !pinned) {
        SSL_set_hostflags(ssl_, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        if (!qore_ssl_set1_host(ssl_, host)) {
            // OpenSSL cannot use the name as a DNS name or IP address (OpenSSL 4.0 refuses names that earlier
            // versions take, such as one with a byte outside of the host name characters).  Without the expected host
            // any certificate issued by a trusted CA would be accepted, so the handshake must fail.  The setup does
            // not fail here, because QUIC has no connect step before it: a target that refuses the datagrams must
            // still be reported as refused, and a host name that cannot be set as the SNI host name as that, on every
            // OpenSSL version.  (A TLS connection over TCP raises in its TLS setup instead, which follows the TCP
            // connect.)  So the handshake refuses every certificate once a server answers (qore#9190)
            SSL_set_verify(ssl_, ssl_verify_mode, rejectHostSetupVerifyCallback);
        }
    }

    // Set ALPN to "h3"
    if (SSL_set_alpn_protos(ssl_, H3_ALPN, H3_ALPN_LEN) != 0) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to set ALPN protocol");
        return -1;
    }

    // Set SNI hostname for virtual hosting
    if (!SSL_set_tlsext_host_name(ssl_, host)) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to set SNI hostname '%s'", qore_msg_host_text(host).c_str());
        return -1;
    }

    // Create ngtcp2 ossl context
    if (ngtcp2_crypto_ossl_ctx_new(&ossl_ctx_, ssl_) != 0) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create ngtcp2 ossl context");
        return -1;
    }

    return 0;
}

// Permissive verify callback for mTLS with ssl_accept_all_certs=true.
// Accepts all client certificates (including self-signed, expired, etc.)
// while still extracting the certificate for inspection.
static int quic_server_accept_all_verify_cb(int preverify_ok, X509_STORE_CTX* ctx) {
    return 1;
}

int QuicSession::setupServerSslCtx(QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
                                    ExceptionSink* xsink, SSL_CTX* shared_ssl_ctx,
                                    int ssl_verify_mode,
                                    bool ssl_accept_all_certs) {
    QoreOpenSSLErrorClearer err_clearer;
    // When mTLS is requested, we must create a per-session SSL_CTX with
    // SSL_CTX_set_verify() — the shared context cannot be used because it
    // was created without client certificate verification. This means 0-RTT
    // session ticket continuity across sessions is not available for mTLS
    // listeners, which is an acceptable trade-off.
    if (shared_ssl_ctx && ssl_verify_mode == SSL_VERIFY_NONE) {
        // Use the shared SSL_CTX (for session ticket key continuity / 0-RTT).
        // Take an explicit reference so the destructor can always call SSL_CTX_free()
        // unconditionally. Without this, if setupServerSslCtx() fails between storing
        // ssl_ctx_ and SSL_new() (which internally up-refs), the ref would be unbalanced.
        SSL_CTX_up_ref(shared_ssl_ctx);
        ssl_ctx_ = shared_ssl_ctx;
        // The shared context already has cert, key, ALPN, TLS 1.3, early data,
        // and ticket settings configured by getOrCreateQuicServerSslCtx()
    } else {
        assert(cert);
        assert(pk);

        ssl_ctx_ = SSL_CTX_new(TLS_server_method());
        if (!ssl_ctx_) {
            xsink->raiseException("QUIC-SSL-ERROR", "failed to create server SSL_CTX");
            return -1;
        }

        // Set minimum TLS version to 1.3 (required for QUIC)
        SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION);
        SSL_CTX_set_max_proto_version(ssl_ctx_, TLS1_3_VERSION);

        // Load the X.509 certificate for the TLS 1.3 handshake
        if (SSL_CTX_use_certificate(ssl_ctx_, cert->getData()) != 1) {
            xsink->raiseException("QUIC-SSL-ERROR", "failed to load server certificate into SSL_CTX");
            return -1;
        }

        // Load the private key for the TLS 1.3 handshake
        EVP_PKEY* pk_data = pk->getData();
        if (!pk_data) {
            xsink->raiseException("QUIC-SSL-ERROR", "server private key getData() returned null");
            return -1;
        }
        if (SSL_CTX_use_PrivateKey(ssl_ctx_, pk_data) != 1) {
            unsigned long ssl_err = ERR_peek_last_error();
            char errbuf[256];
            ERR_error_string_n(ssl_err, errbuf, sizeof(errbuf));
            xsink->raiseException("QUIC-SSL-ERROR",
                "failed to load server private key into SSL_CTX: %s (EVP_PKEY type=%d)",
                errbuf, EVP_PKEY_base_id(pk_data));
            return -1;
        }

        // Verify cert/key match
        if (SSL_CTX_check_private_key(ssl_ctx_) != 1) {
            xsink->raiseException("QUIC-SSL-ERROR", "server certificate and private key do not match");
            return -1;
        }

        // Set ALPN selection callback for the server
        // The server must select "h3" from the client's ALPN list for HTTP/3
        SSL_CTX_set_alpn_select_cb(ssl_ctx_,
            [](SSL*, const unsigned char** out, unsigned char* outlen,
               const unsigned char* in, unsigned int inlen, void*) -> int {
                // Use OpenSSL helper to select "h3" from client's list
                if (SSL_select_next_proto(const_cast<unsigned char**>(out), outlen,
                        H3_ALPN, H3_ALPN_LEN, in, inlen) != OPENSSL_NPN_NEGOTIATED) {
                    return SSL_TLSEXT_ERR_NOACK;
                }
                return SSL_TLSEXT_ERR_OK;
            }, nullptr);

        // Enable client certificate verification if requested (mTLS)
        if (ssl_verify_mode != SSL_VERIFY_NONE) {
            if (ssl_accept_all_certs) {
                // Accept all client certificates (including self-signed) but still
                // extract the cert for inspection via getPeerCertificate()
                SSL_CTX_set_verify(ssl_ctx_, ssl_verify_mode, quic_server_accept_all_verify_cb);
                printd(3, "QuicSession::setupServerSslCtx(): mTLS enabled "
                    "(verify_mode=0x%x, accept_all_certs=true)\n", ssl_verify_mode);
            } else {
                SSL_CTX_set_verify(ssl_ctx_, ssl_verify_mode, peerVerifyCallback);
                if (sock_ && sock_->getEffectiveTrustStore()) {
                    // the in-memory trust store of the listener; the session's own SSL_CTX takes a reference on
                    // the shared, immutable store (qoretechnologies/qore#7248)
                    SSL_CTX_set1_cert_store(ssl_ctx_, sock_->getEffectiveTrustStore()->getStore());
                } else {
                    // Load system default CA certificates for client cert validation; OpenSSL reads the
                    // SSL_CERT_FILE and SSL_CERT_DIR environment variables
                    QoreEnvironmentReadLock env_lock;
                    SSL_CTX_set_default_verify_paths(ssl_ctx_);
                }
                printd(3, "QuicSession::setupServerSslCtx(): mTLS enabled "
                    "(verify_mode=0x%x, accept_all_certs=false)\n", ssl_verify_mode);
            }
        }
    }

    // Create SSL connection from the context
    ssl_ = SSL_new(ssl_ctx_);
    if (!ssl_) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create server SSL object");
        return -1;
    }

    // Configure for QUIC server
    if (ngtcp2_crypto_ossl_configure_server_session(ssl_) != 0) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to configure server SSL session for QUIC");
        return -1;
    }

    SSL_set_accept_state(ssl_);

    // Create ngtcp2 ossl context
    if (ngtcp2_crypto_ossl_ctx_new(&ossl_ctx_, ssl_) != 0) {
        xsink->raiseException("QUIC-SSL-ERROR", "failed to create server ngtcp2 ossl context");
        return -1;
    }

    return 0;
}

// ===== Connection Initialization =====


int QuicSession::initClient(qore_socket_private* sock, ExceptionSink* xsink,
                            const char* host, uint16_t port,
                            const struct sockaddr* local_addr, socklen_t local_addrlen,
                            const struct sockaddr* remote_addr, socklen_t remote_addrlen,
                            int ssl_verify_mode, bool enable_0rtt,
                            QoreSSLCertificate* client_cert, QoreSSLPrivateKey* client_pk) {
    local_idle_timeout_ns_ = get_configured_quic_idle_timeout_ns();

    sock_ = sock;
    is_server_ = false;
    host_ = host;
    port_ = port;

    // Store addresses for path construction
    if (local_addrlen > sizeof(local_addr_) || remote_addrlen > sizeof(remote_addr_)) {
        xsink->raiseException("QUIC-ERROR",
            "address length exceeds sockaddr_storage: local=%d (max %zu), remote=%d (max %zu)",
            (int)local_addrlen, sizeof(local_addr_), (int)remote_addrlen, sizeof(remote_addr_));
        return -1;
    }
    memcpy(&local_addr_, local_addr, local_addrlen);
    local_addrlen_ = local_addrlen;
    memcpy(&remote_addr_, remote_addr, remote_addrlen);
    remote_addrlen_ = remote_addrlen;

    // Set up SSL with certificate verification and optional client cert for mTLS
    if (setupClientSslCtx(host, ssl_verify_mode, xsink, client_cert, client_pk) != 0) {
        return -1;
    }
    ticket_cache_key_ = quic_ticket_cache_key(host, port, ssl_verify_mode, sock, client_cert, pinned_cert_der_);

    // Set up conn_ref for TLS integration
    conn_ref_.get_conn = getConnFromRef;
    conn_ref_.user_data = this;
    SSL_set_app_data(ssl_, &conn_ref_);

    // Attempt 0-RTT: restore a cached session ticket if available
    std::vector<uint8_t> cached_tp;
    if (enable_0rtt) {
        SSL_SESSION* cached_session = nullptr;
        const std::string& origin = ticket_cache_key_;
        if (QuicSessionTicketCache::instance().lookup(origin, &cached_session, cached_tp)) {
            SSL_set_session(ssl_, cached_session);
            SSL_SESSION_free(cached_session);  // SSL_set_session up-refs it
            attempting_0rtt_.store(true, std::memory_order_release);
            printd(3, "QuicSession::initClient(): restoring 0-RTT session for '%s' "
                "(tp_size=%zu)\n", origin.c_str(), cached_tp.size());
        }
    }

    // Generate random connection IDs
    ngtcp2_cid dcid, scid;
    dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
    if (quic_rand_bytes(dcid.data, static_cast<int>(dcid.datalen)) != 1) {
        xsink->raiseException("QUIC-ERROR", "failed to generate random DCID");
        return -1;
    }
    scid.datalen = QUIC_CLIENT_SCID_LEN;
    if (quic_rand_bytes(scid.data, static_cast<int>(scid.datalen)) != 1) {
        xsink->raiseException("QUIC-ERROR", "failed to generate random SCID");
        return -1;
    }
    // the server uses the first connection ID of the client for its path (see serverSpareClientCidsLocked())
    client_cids_.clear();
    try {
        client_cids_.push_back({std::string(reinterpret_cast<const char*>(scid.data), scid.datalen), true, false});
    } catch (const std::bad_alloc&) {
        xsink->raiseException("QUIC-ERROR", "cannot allocate the connection ID records of the connection");
        return -1;
    }
    client_migrations_pending_ = 0;

    // Set up callbacks
    ngtcp2_callbacks callbacks{};
    callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
    callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
    callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
    callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
    callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
    callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
    callbacks.recv_stateless_reset = recvStatelessResetCallback;
    callbacks.update_key = ngtcp2_crypto_update_key_cb;
    callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
    callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
    callbacks.get_path_challenge_data = ngtcp2_crypto_get_path_challenge_data_cb;
    callbacks.version_negotiation = ngtcp2_crypto_version_negotiation_cb;

    // Custom callbacks
    callbacks.rand = randCallback;
    callbacks.get_new_connection_id = getNewConnectionIdCallback;
    callbacks.recv_stream_data = recvStreamDataCallback;
    callbacks.acked_stream_data_offset = ackedStreamDataOffsetCallback;
    callbacks.stream_close = streamCloseCallback;
    // Peer-initiated stream abort: without this the transport has nowhere to
    // report a RESET_STREAM, so a stream the peer abandoned looks alive to the
    // application until the whole session closes.
    //
    // NOTE: ngtcp2's stream_stop_sending callback is deliberately NOT registered.
    // Despite the name it reports a *local* decision ("this endpoint stopped
    // reading"), not a peer STOP_SENDING — a server that finishes reading a
    // request body while still streaming its response would be misread as
    // abandoned.  A peer STOP_SENDING is reported by recv_stop_sending when the
    // frame arrives (see recvStopSendingCallback()).
    callbacks.stream_reset = streamResetCallback;
#if NGTCP2_VERSION_NUM >= 0x011800
    callbacks.recv_stop_sending = recvStopSendingCallback;
#endif
    callbacks.stream_open = streamOpenCallback;
    callbacks.handshake_completed = handshakeCompletedCallback;
    callbacks.extend_max_local_streams_bidi = extendMaxLocalStreamsBidiCallback;
    callbacks.extend_max_stream_data = extendMaxStreamDataCallback;
    callbacks.recv_tx_key = recvTxKeyCallback;

    // Register 0-RTT rejection callback when attempting early data
    if (attempting_0rtt_) {
        callbacks.tls_early_data_rejected = earlyDataRejectedCallback;
    }

    // Connection migration callbacks (RFC 9000 §9)
    callbacks.path_validation = pathValidationCallback;
    callbacks.begin_path_validation = beginPathValidationCallback;
    callbacks.remove_connection_id = removeConnectionIdCallback;
    callbacks.dcid_status = dcidStatusCallback;

    // RFC 9221: QUIC datagram callback
    callbacks.recv_datagram = recvDatagramCallback;

    // Settings
    ngtcp2_settings settings;
    ngtcp2_settings_default(&settings);
    settings.initial_ts = timestamp();
#ifdef DEBUG
    settings.initial_ts += quic_test_clock_step_back_ns();
    if (quic_test_pmtud_disabled()) {
        settings.no_pmtud = 1;
    }
#endif
    if (quic_ngtcp2_log_enabled()) {
        settings.log_printf = quic_ngtcp2_log_printf;
    } else if (size_t lines = quic_stall_trace_lines()) {
        // keep the connection's last ngtcp2 log lines for the unanswered-request diagnostic
        trace_ring_.resize(lines);
        settings.log_printf = traceRingPrintf;
    }

    // Transport parameters
    ngtcp2_transport_params params;
    ngtcp2_transport_params_default(&params);
    params.initial_max_streams_uni = QUIC_INITIAL_MAX_STREAMS_UNI;
    params.initial_max_streams_bidi = QUIC_INITIAL_MAX_STREAMS_BIDI;
    params.initial_max_data = QUIC_CLIENT_INITIAL_MAX_DATA;
    params.initial_max_stream_data_bidi_local = QUIC_CLIENT_INITIAL_MAX_STREAM_DATA;
#ifdef DEBUG
    if (qore_dbg_quic_small_client_stream_window.load(std::memory_order_relaxed)) {
        // Keep the production ratio. An unread response can occupy a full connection window,
        // so another stream can progress only if the connection credit is returned on receipt.
        params.initial_max_data = QUIC_SERVER_INITIAL_MAX_STREAM_DATA;
        params.initial_max_stream_data_bidi_local = QUIC_SERVER_INITIAL_MAX_STREAM_DATA;
    }
#endif
    params.initial_max_stream_data_bidi_remote = QUIC_CLIENT_INITIAL_MAX_STREAM_DATA;
    params.initial_max_stream_data_uni = QUIC_CLIENT_INITIAL_MAX_STREAM_DATA;
    // Idle timeout: ngtcp2 default is 0 (no timeout), which prevents cleanup of
    // lost connections and enables resource exhaustion.
    params.max_idle_timeout = local_idle_timeout_ns_;
    params.active_connection_id_limit = QUIC_ACTIVE_CONNECTION_ID_LIMIT;
    // RFC 9221: Advertise willingness to receive QUIC DATAGRAM frames
    params.max_datagram_frame_size = QUIC_MAX_DATAGRAM_FRAME_SIZE;

    // Build path from actual socket addresses
    ngtcp2_path path;
    path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&local_addr_);
    path.local.addrlen = local_addrlen_;
    path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&remote_addr_);
    path.remote.addrlen = remote_addrlen_;

    // Create client connection
    int rv = ngtcp2_conn_client_new(&conn_, &dcid, &scid, &path,
                                    NGTCP2_PROTO_VER_V1,
                                    &callbacks, &settings, &params,
                                    nullptr, this);
    if (rv != 0) {
        xsink->raiseException("QUIC-ERROR", "ngtcp2_conn_client_new failed: %s",
                              ngtcp2_strerror(rv));
        return -1;
    }

    // Set TLS native handle (for ossl backend, pass ossl_ctx_ not ssl_)
    ngtcp2_conn_set_tls_native_handle(conn_, ossl_ctx_);

    // Decode and set 0-RTT transport params after connection is created
    if (attempting_0rtt_ && !cached_tp.empty()) {
        rv = ngtcp2_conn_decode_and_set_0rtt_transport_params(conn_, cached_tp.data(), cached_tp.size());
        if (rv != 0) {
            printd(2, "QuicSession::initClient(): 0-RTT transport params decode failed: %s\n",
                ngtcp2_strerror(rv));
            attempting_0rtt_.store(false, std::memory_order_release);
        }
    }

    return 0;
}

int QuicSession::initServer(qore_socket_private* sock, ExceptionSink* xsink,
                            const ngtcp2_pkt_hd* initial_hdr,
                            QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
                            const struct sockaddr* local_addr, socklen_t local_addrlen,
                            const struct sockaddr* remote_addr, socklen_t remote_addrlen,
                            QoreDatagramDispatcher* dispatcher,
                            SSL_CTX* shared_ssl_ctx,
                            int ssl_verify_mode,
                            bool ssl_accept_all_certs,
                            const ngtcp2_cid* retry_odcid) {
    local_idle_timeout_ns_ = get_configured_quic_idle_timeout_ns();

    sock_ = sock;
    is_server_ = true;
    dispatcher_ = dispatcher;
    if (sock) {
        fast_ctx_ = sock->getOrCreateFastContext();
    }

    // Store addresses for path construction
    if (local_addrlen > sizeof(local_addr_) || remote_addrlen > sizeof(remote_addr_)) {
        xsink->raiseException("QUIC-ERROR",
            "address length exceeds sockaddr_storage: local=%d (max %zu), remote=%d (max %zu)",
            (int)local_addrlen, sizeof(local_addr_), (int)remote_addrlen, sizeof(remote_addr_));
        return -1;
    }
    memcpy(&local_addr_, local_addr, local_addrlen);
    local_addrlen_ = local_addrlen;
    memcpy(&remote_addr_, remote_addr, remote_addrlen);
    remote_addrlen_ = remote_addrlen;

    // Set up SSL with cert/key for TLS 1.3 (use shared SSL_CTX if provided)
    // When mTLS is requested (ssl_verify_mode != SSL_VERIFY_NONE), the shared context
    // is bypassed and a per-session context with client certificate verification is created
    if (setupServerSslCtx(cert, pk, xsink, shared_ssl_ctx, ssl_verify_mode, ssl_accept_all_certs) != 0) {
        return -1;
    }

    // Set up conn_ref for TLS integration
    conn_ref_.get_conn = getConnFromRef;
    conn_ref_.user_data = this;
    SSL_set_app_data(ssl_, &conn_ref_);

    // Generate server CID and store it
    ngtcp2_cid scid;
    scid.datalen = NGTCP2_MAX_CIDLEN;
    if (quic_rand_bytes(scid.data, static_cast<int>(scid.datalen)) != 1) {
        xsink->raiseException("QUIC-ERROR", "failed to generate random server CID");
        return -1;
    }
    scid_ = scid;

    // Set up callbacks
    ngtcp2_callbacks callbacks{};
    callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
    callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
    callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
    callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
    callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
    callbacks.update_key = ngtcp2_crypto_update_key_cb;
    callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
    callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
    callbacks.get_path_challenge_data = ngtcp2_crypto_get_path_challenge_data_cb;
    callbacks.version_negotiation = ngtcp2_crypto_version_negotiation_cb;

    // Custom callbacks
    callbacks.rand = randCallback;
    callbacks.get_new_connection_id = getNewConnectionIdCallback;
    callbacks.recv_stream_data = recvStreamDataCallback;
    callbacks.acked_stream_data_offset = ackedStreamDataOffsetCallback;
    callbacks.stream_close = streamCloseCallback;
    // Peer-initiated stream abort: without this the transport has nowhere to
    // report a RESET_STREAM, so a stream the peer abandoned looks alive to the
    // application until the whole session closes.
    //
    // NOTE: ngtcp2's stream_stop_sending callback is deliberately NOT registered.
    // Despite the name it reports a *local* decision ("this endpoint stopped
    // reading"), not a peer STOP_SENDING — a server that finishes reading a
    // request body while still streaming its response would be misread as
    // abandoned.  A peer STOP_SENDING is reported by recv_stop_sending when the
    // frame arrives (see recvStopSendingCallback()).
    callbacks.stream_reset = streamResetCallback;
#if NGTCP2_VERSION_NUM >= 0x011800
    callbacks.recv_stop_sending = recvStopSendingCallback;
#endif
    callbacks.stream_open = streamOpenCallback;
    callbacks.handshake_completed = handshakeCompletedCallback;
    callbacks.extend_max_remote_streams_bidi = extendMaxRemoteStreamsBidiCallback;
    callbacks.extend_max_stream_data = extendMaxStreamDataCallback;
    callbacks.recv_tx_key = recvTxKeyCallback;

    // Connection migration callbacks (RFC 9000 §9)
    callbacks.path_validation = pathValidationCallback;
    callbacks.begin_path_validation = beginPathValidationCallback;
    callbacks.remove_connection_id = removeConnectionIdCallback;
    callbacks.dcid_status = dcidStatusCallback;

    // RFC 9221: QUIC datagram callback
    callbacks.recv_datagram = recvDatagramCallback;

    // Settings
    ngtcp2_settings settings;
    ngtcp2_settings_default(&settings);
    settings.initial_ts = timestamp();
#ifdef DEBUG
    settings.initial_ts += quic_test_clock_step_back_ns();
    if (quic_test_pmtud_disabled()) {
        settings.no_pmtud = 1;
    }
#endif
    if (quic_ngtcp2_log_enabled()) {
        settings.log_printf = quic_ngtcp2_log_printf;
    }
    // A client returning a valid Retry token has a validated address: ngtcp2 then buffers an Initial
    // whose CRYPTO data does not start the ClientHello instead of asking for another Retry
    // (ngtcp2_conn.c conn_recv_handshake_cpkt); ngtcp2 copies the token
    if (retry_odcid) {
        settings.token = initial_hdr->token;
        settings.tokenlen = initial_hdr->tokenlen;
        settings.token_type = NGTCP2_TOKEN_TYPE_RETRY;
    }

    // Transport parameters
    ngtcp2_transport_params params;
    ngtcp2_transport_params_default(&params);
    params.initial_max_streams_uni = QUIC_INITIAL_MAX_STREAMS_UNI;
    params.initial_max_streams_bidi = QUIC_INITIAL_MAX_STREAMS_BIDI;
    params.initial_max_stream_data_bidi_local = QUIC_SERVER_INITIAL_MAX_STREAM_DATA;
    params.initial_max_stream_data_bidi_remote = QUIC_SERVER_INITIAL_MAX_STREAM_DATA;
    params.initial_max_stream_data_uni = QUIC_SERVER_INITIAL_MAX_STREAM_DATA;
    params.initial_max_data = QUIC_SERVER_INITIAL_MAX_DATA;
    // Idle timeout: ngtcp2 default is 0 (no timeout), which allows malicious clients
    // to hold server sessions open indefinitely.
    params.max_idle_timeout = local_idle_timeout_ns_;
    params.active_connection_id_limit = QUIC_ACTIVE_CONNECTION_ID_LIMIT;
#ifdef DEBUG
    // a test runs the connection out of the client's spare connection IDs after fewer migrations (qore#7847)
    if (int64_t test_limit = quic_test_server_active_cid_limit.load(std::memory_order_acquire)) {
        params.active_connection_id_limit = static_cast<uint64_t>(test_limit);
    }
#endif
    // RFC 9221: Advertise willingness to receive QUIC DATAGRAM frames
    params.max_datagram_frame_size = QUIC_MAX_DATAGRAM_FRAME_SIZE;
    if (retry_odcid) {
        // RFC 9000 section 7.3: after a Retry, original_destination_connection_id is the client's
        // first DCID and retry_source_connection_id the SCID of the Retry, which the client now uses
        // as its DCID
        params.original_dcid = *retry_odcid;
        params.retry_scid = initial_hdr->dcid;
        params.retry_scid_present = 1;
    } else {
        params.original_dcid = initial_hdr->dcid;
    }
    params.original_dcid_present = 1;

    // the stateless reset token of the initial connection ID: from the listener's static key, so that the listener
    // can reset the connection also after a restart (qore#6931), or from a random secret if it has none
    if (!dispatcher_ || !dispatcher_->makeStatelessResetToken(scid.data, scid.datalen,
            params.stateless_reset_token)) {
        uint8_t secret[32];
        if (quic_rand_bytes(secret, sizeof(secret)) != 1) {
            OPENSSL_cleanse(secret, sizeof(secret));
            xsink->raiseException("QUIC-ERROR", "failed to generate random secret");
            return -1;
        }
        int sr_rv = ngtcp2_crypto_generate_stateless_reset_token(
            params.stateless_reset_token, secret, sizeof(secret), &scid);
        OPENSSL_cleanse(secret, sizeof(secret));
        if (sr_rv != 0) {
            xsink->raiseException("QUIC-ERROR", "failed to generate stateless reset token");
            return -1;
        }
    }
    params.stateless_reset_token_present = 1;

    // Build path from actual socket addresses
    ngtcp2_path path;
    path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&local_addr_);
    path.local.addrlen = local_addrlen_;
    path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&remote_addr_);
    path.remote.addrlen = remote_addrlen_;

    // Create server connection
    int rv = ngtcp2_conn_server_new(&conn_, &initial_hdr->scid, &scid, &path,
                                    initial_hdr->version,
                                    &callbacks, &settings, &params,
                                    nullptr, this);
    if (rv != 0) {
        xsink->raiseException("QUIC-ERROR", "ngtcp2_conn_server_new failed: %s",
                              ngtcp2_strerror(rv));
        return -1;
    }

    // Set TLS native handle (for ossl backend, pass ossl_ctx_ not ssl_)
    ngtcp2_conn_set_tls_native_handle(conn_, ossl_ctx_);

    // Register CIDs with dispatcher for CID-based packet routing
    if (dispatcher_) {
        // Register server's own SCID — this is what the client will use as DCID
        // after receiving the server's first response
        std::string scid_str(reinterpret_cast<const char*>(scid_.data), scid_.datalen);
        dispatcher_->registerConnectionId(scid_str, session_id_);

        // Also register the client's original DCID — during the handshake,
        // the client may send additional packets (e.g., coalesced Handshake)
        // using the original DCID before it learns the server's SCID.
        // Store it for explicit cleanup — ngtcp2_conn_get_scid() may not
        // include it after ngtcp2 retires it post-handshake.
        odcid_registered_.assign(reinterpret_cast<const char*>(initial_hdr->dcid.data),
                                 initial_hdr->dcid.datalen);
        dispatcher_->registerConnectionId(odcid_registered_, session_id_);
    }

    return 0;
}

// ===== HTTP/3 Setup =====

int QuicSession::resetHttp3(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (h3_conn_) {
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
    }
    // Clear all stream state from the rejected 0-RTT attempt: streams opened during
    // 0-RTT (including internal uni-streams created by nghttp3) were discarded by ngtcp2
    streams_.clear();
    client_send_snapshots_.clear();
    body_data_.clear();
    streaming_body_data_.clear();
    responded_streams_.clear();
    pending_length_resets_.clear();
    updateKeepAliveAfterStreamStateChangeLocked();
    // Clear any pre-H3 buffered data and completed streams from the 0-RTT attempt
    pre_h3_buffer_.clear();
    pre_h3_buffer_size_ = 0;
    while (!completed_streams_.empty()) {
        completed_streams_.pop();
    }
    has_completed_streams_.store(false, std::memory_order_release);

    printd(2, "QuicSession::resetHttp3(): HTTP/3 layer torn down for re-initialization "
        "(session %lld)\n", (int64)session_id_);

    return setupHttp3(xsink);
}

int QuicSession::setupHttp3(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (h3_conn_) {
        return 0;  // already set up
    }

    nghttp3_callbacks h3_cbs{};
    h3_cbs.begin_headers = h3BeginHeadersCallback;
    h3_cbs.recv_header = h3RecvHeaderCallback;
    h3_cbs.recv_trailer = h3RecvTrailerCallback;
    h3_cbs.end_headers = h3EndHeadersCallback;
    h3_cbs.recv_data = h3RecvDataCallback;
    h3_cbs.end_stream = h3EndStreamCallback;
    // NOTE: deferred_consume is NOT registered because the QPACK dynamic
    // table is disabled below (capacity=0, blocked_streams=0).  Without
    // the dynamic table, nghttp3 never calls deferred_consume, so there
    // is no risk of ngtcp2 flow-control offset drift.  Static Huffman
    // encoding is sufficient; the dynamic table adds complexity for
    // marginal compression gain.
    h3_cbs.stop_sending = h3StopSendingCallback;
    h3_cbs.reset_stream = h3ResetStreamCallback;
    h3_cbs.acked_stream_data = h3AckedStreamDataCallback;
    h3_cbs.shutdown = h3ShutdownCallback;
    // RFC 9220: Detect remote peer's enable_connect_protocol setting
#if NGHTTP3_VERSION_NUM >= 0x010e00  // v1.14.0+
    h3_cbs.recv_settings2 = h3RecvSettings2Callback;
#else
    h3_cbs.recv_settings = h3RecvSettingsCallback;
#endif

    nghttp3_settings h3_settings;
    nghttp3_settings_default(&h3_settings);
    // Disable QPACK dynamic table — eliminates the need for deferred_consume
    h3_settings.qpack_max_dtable_capacity = 0;
    h3_settings.qpack_blocked_streams = 0;
    // RFC 9220: Server advertises Extended CONNECT support for WebSocket over HTTP/3 unless its socket disabled it
    if (is_server_ && enable_connect_protocol_) {
        h3_settings.enable_connect_protocol = 1;
    }
    // RFC 9297: Enable HTTP/3 datagrams (SETTINGS_H3_DATAGRAM)
    h3_settings.h3_datagram = 1;
    // the limit of the header section that this side accepts; nghttp3 does not enforce it, the header callbacks do
    // (qore#6867)
    h3_settings.max_field_section_size = max_header_list_size_.load(std::memory_order_relaxed);

    auto* mem = nghttp3_mem_default();

    int rv;
    if (is_server_) {
        rv = nghttp3_conn_server_new(&h3_conn_, &h3_cbs, &h3_settings, mem, this);
    } else {
        rv = nghttp3_conn_client_new(&h3_conn_, &h3_cbs, &h3_settings, mem, this);
    }

    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to create HTTP/3 connection: %s",
                              nghttp3_strerror(rv));
        return -1;
    }

    // Open and bind control stream
    int64_t ctrl_stream_id;
    rv = ngtcp2_conn_open_uni_stream(conn_, &ctrl_stream_id, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to open control stream: %s",
                              ngtcp2_strerror(rv));
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
        return -1;
    }
    rv = nghttp3_conn_bind_control_stream(h3_conn_, ctrl_stream_id);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to bind control stream: %s",
                              nghttp3_strerror(rv));
        // Shut down the already-opened control stream at the transport layer
        ngtcp2_conn_shutdown_stream_write(conn_, 0, ctrl_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
        return -1;
    }

    // Open and bind QPACK encoder + decoder streams
    int64_t qpack_enc_stream_id, qpack_dec_stream_id;
    rv = ngtcp2_conn_open_uni_stream(conn_, &qpack_enc_stream_id, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to open QPACK encoder stream: %s",
                              ngtcp2_strerror(rv));
        ngtcp2_conn_shutdown_stream_write(conn_, 0, ctrl_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
        return -1;
    }
    rv = ngtcp2_conn_open_uni_stream(conn_, &qpack_dec_stream_id, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to open QPACK decoder stream: %s",
                              ngtcp2_strerror(rv));
        ngtcp2_conn_shutdown_stream_write(conn_, 0, ctrl_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        ngtcp2_conn_shutdown_stream_write(conn_, 0, qpack_enc_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
        return -1;
    }
    rv = nghttp3_conn_bind_qpack_streams(h3_conn_, qpack_enc_stream_id, qpack_dec_stream_id);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to bind QPACK streams: %s",
                              nghttp3_strerror(rv));
        ngtcp2_conn_shutdown_stream_write(conn_, 0, qpack_enc_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        ngtcp2_conn_shutdown_stream_write(conn_, 0, qpack_dec_stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        // NOTE: nghttp3_conn_del() cleans up all registered streams including the
        // control stream opened earlier; the underlying QUIC streams are cleaned up
        // when the QUIC connection is destroyed
        nghttp3_conn_del(h3_conn_);
        h3_conn_ = nullptr;
        return -1;
    }

    // HTTP/3 control + QPACK streams have data to send
    pending_write_.store(true, std::memory_order_release);

    // Tell nghttp3 how many bidirectional streams the client is allowed to open.
    // This must match the initial_max_streams_bidi we advertised in our QUIC transport
    // params.  Without this call conn->remote.bidi.max_client_streams stays at 0,
    // causing NGHTTP3_ERR_H3_ID_ERROR for every PRIORITY_UPDATE frame the client sends,
    // which in turn corrupts the read-state machine and triggers an assertion on the
    // next packet.  Only the server side needs this — on the client we are the one
    // sending PRIORITY_UPDATE frames.
    if (is_server_) {
        nghttp3_conn_set_max_client_streams_bidi(h3_conn_, QUIC_INITIAL_MAX_STREAMS_BIDI);
    }

    // Replay any stream data that arrived before HTTP/3 was initialized
    if (!pre_h3_buffer_.empty()) {
        ngtcp2_tstamp ts = ngtcp2_conn_get_timestamp(conn_);
        for (auto& buf : pre_h3_buffer_) {
            nghttp3_ssize nconsumed = nghttp3_conn_read_stream2(
                h3_conn_, buf.stream_id, buf.data.data(), buf.data.size(),
                buf.fin ? 1 : 0, ts);
            if (nconsumed < 0) {
                xsink->raiseException("QUIC-HTTP3-ERROR",
                    "failed to replay buffered stream data on stream %" PRId64 ": %s",
                    buf.stream_id, nghttp3_strerror(static_cast<int>(nconsumed)));
                // Shut down the uni-streams at the transport layer before
                // destroying the HTTP/3 connection.  nghttp3_conn_del() only
                // cleans up the HTTP/3 state; the underlying ngtcp2 streams
                // must be explicitly shut down to avoid leaking them.
                ngtcp2_conn_shutdown_stream_write(conn_, 0, ctrl_stream_id,
                    NGHTTP3_H3_INTERNAL_ERROR);
                ngtcp2_conn_shutdown_stream_write(conn_, 0, qpack_enc_stream_id,
                    NGHTTP3_H3_INTERNAL_ERROR);
                ngtcp2_conn_shutdown_stream_write(conn_, 0, qpack_dec_stream_id,
                    NGHTTP3_H3_INTERNAL_ERROR);
                nghttp3_conn_del(h3_conn_);
                h3_conn_ = nullptr;
                // Clear stale buffer to prevent double-replay on retry
                pre_h3_buffer_.clear();
                pre_h3_buffer_size_ = 0;
                return -1;
            }
            // Extend flow control for the replayed data
            ngtcp2_conn_extend_max_stream_offset(conn_, buf.stream_id,
                                                  static_cast<uint64_t>(nconsumed));
            ngtcp2_conn_extend_max_offset(conn_, static_cast<uint64_t>(nconsumed));
        }
        pre_h3_buffer_.clear();
        pre_h3_buffer_size_ = 0;
    }

    return 0;
}

// ===== Packet I/O =====

bool QuicSession::serverHoldsSpareClientCid() {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (serverSpareClientCidsLocked() > 0) {
        return true;
    }
#ifdef DEBUG
    quic_test_client_spare_cid_blocks.fetch_add(1, std::memory_order_acq_rel);
#endif
    return false;
}

int64_t QuicSession::serverSpareClientCidsLocked() const {
    int64_t spare = -static_cast<int64_t>(client_migrations_pending_);
    for (const ClientCid& c : client_cids_) {
        if (!c.used && !c.taken) {
            ++spare;
        }
    }
    return spare;
}

void QuicSession::noteReceivedDcidLocked(const uint8_t* data, size_t len) {
    // a 1-RTT packet (short header): its destination connection ID, of the client's length, follows the first byte;
    // a datagram that coalesces packets starts with the first one
    if (len <= QUIC_CLIENT_SCID_LEN || (data[0] & 0x80)) {
        return;
    }
    for (size_t i = 0, n = client_cids_.size(); i < n; ++i) {
        ClientCid& c = client_cids_[i];
        if (c.cid.size() != QUIC_CLIENT_SCID_LEN || memcmp(c.cid.data(), data + 1, QUIC_CLIENT_SCID_LEN)) {
            continue;
        }
        if (c.used) {
            // a connection ID that the server used before tells nothing about a migration
            return;
        }
        c.used = true;
        c.taken = false;
        // the server took the unused connection IDs received before this one for the paths of the migrations before
        // the last one, at most one for each (none for a path that it received nothing on)
        if (client_migrations_pending_) {
            uint64_t before = client_migrations_pending_ - 1;
            for (size_t j = 0; j < i && before; ++j) {
                if (!client_cids_[j].used && !client_cids_[j].taken) {
                    client_cids_[j].taken = true;
                    --before;
                }
            }
            client_migrations_pending_ = 0;
        }
        return;
    }
}

int QuicSession::readPacketLocked(const uint8_t* data, size_t len,
                                  const ngtcp2_path& path, ExceptionSink* xsink) {
    if (!conn_) {
        xsink->raiseException("QUIC-ERROR", "QUIC connection not initialized");
        return -1;
    }
    // a dropped or fatally-errored connection must not process further packets, nor one closed by its idle timeout:
    // ngtcp2 does not change its state then and would process them, so a late packet could add data to a body that was
    // reported as incomplete (issue #9817)
    if (dropped_.load(std::memory_order_acquire) || fatal_error_.load(std::memory_order_acquire)
            || idle_closed_.load(std::memory_order_acquire)) {
        return 0;
    }

    ngtcp2_pkt_info pi{};

    // data was received on the connection; see qore_socket_private::last_data_recv_us
    if (len > 0 && sock_) {
        sock_->markDataReceived();
    }
    last_rx_ts_ = nowLocked();
    // the TLS handshake runs in ngtcp2_conn_read_pkt(): the error queue must only hold the errors it raises, so that
    // raiseReadErrorLocked() can tell why it failed (the queue is per thread, and this thread drives other
    // connections too), and any errors left on early return or success are drained on exit
    QoreOpenSSLErrorClearer err_clearer;
    int rv;
#ifdef DEBUG
    bool hook_handled = false;
    // dbg_quic_drop_session_input(): the client's packets are lost, so nothing it sent is processed (qore#9520)
    if (is_server_ && qore_dbg_quic_drop_input_session.load(std::memory_order_acquire) == session_id_) {
        qore_dbg_quic_dropped_input.fetch_add(1, std::memory_order_acq_rel);
        rv = 0;
        hook_handled = true;
    } else if (auto hook = qore_dbg_quic_read_pkt_hook.load(std::memory_order_acquire)) {
        rv = hook(this, 0, hook_handled);
    }
    if (!hook_handled) {
        rv = ngtcp2_conn_read_pkt(conn_, &path, &pi, data, len, last_rx_ts_);
    }
#else
    rv = ngtcp2_conn_read_pkt(conn_, &path, &pi, data, len, last_rx_ts_);
#endif
    if (rv != 0) {
        // Handle specific error codes
        if (rv == NGTCP2_ERR_DRAINING || rv == NGTCP2_ERR_CLOSING) {
            // the peer closed the connection, or it is closing: the threads waiting for the SETTINGS see it closed,
            // and so do those waiting for a stream to drain, as nothing more can be sent (waitForStreamDrain() then
            // returns -1): a handler whose send waited for a full stream buffer waited until its own timeout for a
            // peer that had closed the connection (qoretechnologies/qore#7282); the data received before the close
            // stays readable, so the session is not marked closed for its readers here
            wakeSettingsWaiters();
            notifyStreamDrain();
            return 0;  // connection closing gracefully
        }
        // A server receives these for a client Initial whose CRYPTO data does not start the
        // ClientHello: the client's first datagram was lost or reordered, which is routine because
        // a ClientHello with a post-quantum key share spans two datagrams (ngtcp2_conn.c
        // conn_recv_handshake_cpkt: "Client Hello might not fit into single Initial packet").
        // ngtcp2 asks the server to validate the address with a Retry (ERR_RETRY) or to drop the
        // connection silently (ERR_DROP_CONN); either way the connection must not be closed with a
        // CONNECTION_CLOSE, which the client takes as a failed handshake.  The caller drops the
        // session, and the client's retransmitted Initial starts a new one.
        if (is_server_ && (rv == NGTCP2_ERR_RETRY || rv == NGTCP2_ERR_DROP_CONN)) {
            retry_requested_.store(rv == NGTCP2_ERR_RETRY, std::memory_order_release);
            dropped_.store(true, std::memory_order_release);
            wakeSettingsWaiters();
            notifyStreamDrain();
            xsink->raiseException("QUIC-DROP-CONN", "the client Initial does not start the ClientHello "
                "(%s); dropping the connection without CONNECTION_CLOSE so the client retransmits",
                ngtcp2_strerror(rv));
            return -1;
        }
        recordLocalCloseErrorLocked(rv);
        if (ngtcp2_err_is_fatal(rv)) {
            fatal_error_.store(true, std::memory_order_release);
        }
        wakeSettingsWaiters();
        notifyStreamDrain();
        raiseReadErrorLocked(rv, xsink);
        return -1;
    }

    if (!is_server_) {
        noteReceivedDcidLocked(data, len);
    }

    // Signal that we have pending ACKs/crypto data to flush.
    // NOTE: This is set unconditionally because ngtcp2_conn_read_pkt() always
    // generates ACK frames that need to be sent.  Skipping this would cause
    // delayed ACKs and potential retransmissions from the peer.
    pending_write_.store(true, std::memory_order_release);
#ifdef DEBUG
    quic_test_count_rx(is_server_);
    // the packet can have acknowledged the data in flight (issue #7354)
    if (qore_dbg_quic_idle_waiters.load(std::memory_order_acquire)) {
        qore_dbg_quic_notify_idle_waiters();
    }
#endif

    return 0;
}

void QuicSession::recordLocalCloseErrorLocked(int rv) {
    if (has_local_ccerr_) {
        return;
    }
    if (rv == NGTCP2_ERR_CRYPTO) {
        uint8_t alert = conn_ ? ngtcp2_conn_get_tls_alert2(conn_) : 0;
        ngtcp2_ccerr_set_tls_alert(&local_ccerr_, alert, nullptr, 0);
    } else {
        ngtcp2_ccerr_set_liberr(&local_ccerr_, rv, nullptr, 0);
    }
    has_local_ccerr_ = true;
}

void QuicSession::setConnectionRefused() {
    static constexpr char reason[] = "too many connections";
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!has_local_ccerr_) {
        ngtcp2_ccerr_set_transport_error(&local_ccerr_, NGTCP2_CONNECTION_REFUSED,
            reinterpret_cast<const uint8_t*>(reason), sizeof(reason) - 1);
        has_local_ccerr_ = true;
    }
}

void QuicSession::raiseReadErrorLocked(int rv, ExceptionSink* xsink) {
    // the last OpenSSL error is reported for a failure that is not a refused certificate
    unsigned long ssl_err = ERR_peek_last_error();
    // OpenSSL reports a handshake aborted by the certificate verification with this reason; the queue was cleared
    // before the packet was read (see readPacketLocked()), so it refers to this connection's handshake
    bool verify_failed = false;
    while (unsigned long e = ERR_get_error()) {
        if (ERR_GET_LIB(e) == ERR_LIB_SSL && ERR_GET_REASON(e) == SSL_R_CERTIFICATE_VERIFY_FAILED) {
            verify_failed = true;
        }
    }

    char ssl_err_buf[256];
    ERR_error_string_n(ssl_err, ssl_err_buf, sizeof(ssl_err_buf));

    if (verify_failed && ssl_) {
        // As for a TLS connection over TCP (see SSLSocketHelper::handleErrorIntern()): callers must tell a refused
        // certificate apart from a failed connection, which can be retried, without parsing the description
        long verify_result = verify_error_code_ != X509_V_OK ? verify_error_code_ : SSL_get_verify_result(ssl_);
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("QUIC TLS handshake failed: %s",
            ssl_err_buf));
        if (!verify_error_.empty()) {
            desc->concat(": ");
            desc->concat(verify_error_);
        } else {
            // no verify callback recorded the reason
            desc->sprintf(": verify error %ld: %s", verify_result, X509_verify_cert_error_string(verify_result));
        }
        ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
        arg->setKeyValue("ssl_verify_error", static_cast<int64>(verify_result), xsink);
        if (verify_error_code_ != X509_V_OK) {
            arg->setKeyValue("ssl_verify_depth", static_cast<int64>(verify_error_depth_), xsink);
        }
        xsink->raiseExceptionArg("SOCKET-SSL-ERROR", arg.release(), desc.release());
        return;
    }

    // Get more detailed error info from ngtcp2 and OpenSSL
    const ngtcp2_ccerr* ccerr = ngtcp2_conn_get_ccerr(conn_);
    int tls_error = ngtcp2_conn_get_tls_error(conn_);
    int ssl_get_err = ssl_ ? SSL_get_error(ssl_, 0) : -1;
    xsink->raiseException("QUIC-READ-ERROR",
        "ngtcp2_conn_read_pkt failed: %s (rv=%d); ccerr: type=%d error_code=0x%llx; "
        "tls_error=%d; ssl_err: %s; SSL_get_error=%d",
        ngtcp2_strerror(rv), rv,
        static_cast<int>(ccerr->type), static_cast<long long>(ccerr->error_code),
        tls_error, ssl_err_buf, ssl_get_err);
}

void QuicSession::recordVerifyError(X509_STORE_CTX* x509_ctx, const char* desc) {
    verify_error_code_ = X509_STORE_CTX_get_error(x509_ctx);
    verify_error_depth_ = X509_STORE_CTX_get_error_depth(x509_ctx);
    verify_error_ = desc;
}

int QuicSession::peerVerifyCallback(int preverify_ok, X509_STORE_CTX* x509_ctx) {
    if (preverify_ok) {
        return preverify_ok;
    }
    // NOTE: called from OpenSSL (C code): C++ exceptions must not propagate
    try {
        SSL* ssl = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(x509_ctx, SSL_get_ex_data_X509_STORE_CTX_idx()));
        auto* conn_ref = ssl ? static_cast<ngtcp2_crypto_conn_ref*>(SSL_get_app_data(ssl)) : nullptr;
        if (conn_ref && conn_ref->user_data) {
            SimpleRefHolder<QoreStringNode> desc(q_ssl_get_verify_error_desc(x509_ctx));
            static_cast<QuicSession*>(conn_ref->user_data)->recordVerifyError(x509_ctx, desc->c_str());
        }
    } catch (...) {
        // the reason is optional: the error raised for the refused handshake still has the verification result
    }
    return preverify_ok;
}

int QuicSession::rejectHostSetupVerifyCallback(int preverify_ok, X509_STORE_CTX* x509_ctx) {
    if (preverify_ok) {
        X509_STORE_CTX_set_error(x509_ctx, X509_V_ERR_APPLICATION_VERIFICATION);
    }
    // NOTE: called from OpenSSL (C code): C++ exceptions must not propagate
    try {
        SSL* ssl = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(x509_ctx, SSL_get_ex_data_X509_STORE_CTX_idx()));
        auto* conn_ref = ssl ? static_cast<ngtcp2_crypto_conn_ref*>(SSL_get_app_data(ssl)) : nullptr;
        if (conn_ref && conn_ref->user_data) {
            static_cast<QuicSession*>(conn_ref->user_data)->recordVerifyError(x509_ctx, "OpenSSL cannot use the "
                "host name as the host that the certificate of the server must be valid for");
        }
    } catch (...) {
        // the reason is optional: the error raised for the refused handshake still has the verification result
    }
    return 0;
}

int QuicSession::pinnedCertVerifyCallback(X509_STORE_CTX* x509_ctx, void* arg) {
    QuicSession* session = static_cast<QuicSession*>(arg);
    assert(session);
    // unlike SSLSocketHelper::pinnedCertVerifyCallback(), the certificate of the peer is not captured here: a QUIC
    // connection gives it with getPeerCertificate() from its TLS session (Socket::getQuicPeerCertificate()), which
    // keeps it after a handshake with a pin as after one without, and no verification callback of a QUIC client
    // connection captures it for Socket::getRemoteCertificate()
    int rc = q_ssl_check_pinned_cert(x509_ctx, session->pinned_cert_der_);
    if (!rc) {
        // NOTE: called from OpenSSL (C code): C++ exceptions must not propagate
        try {
            // the reason, without the contents of either certificate (see raiseReadErrorLocked())
            session->recordVerifyError(x509_ctx, QORE_SSL_PINNED_CERT_MISMATCH);
        } catch (...) {
            // the reason is optional: the error raised for the refused handshake still has the verification result
        }
    }
    return rc;
}

#ifdef DEBUG
namespace {
struct QuicClientStreamClosedGuard {
    std::atomic<bool>& flag;
    ~QuicClientStreamClosedGuard() {
        if (flag.exchange(false, std::memory_order_acq_rel)) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::ClientStreamClosed);
        }
    }
};
}
#endif

int QuicSession::readPacket(const uint8_t* data, size_t len,
                            const ngtcp2_path& path, ExceptionSink* xsink) {
#ifdef DEBUG
    QuicClientStreamClosedGuard stream_closed_guard{dbg_stream_closed_};
#endif
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return readPacketLocked(data, len, path, xsink);
}

#ifdef DEBUG
std::atomic<QuicReadPktTestHook> qore_dbg_quic_read_pkt_hook{nullptr};
std::atomic<int64_t> qore_dbg_quic_drop_input_session{0};
std::atomic<int64_t> qore_dbg_quic_dropped_input{0};
std::atomic<int64_t> qore_dbg_quic_pause_checks_session{0};
std::atomic<bool> qore_dbg_quic_cleanup_every_pass{false};
#endif

int QuicSession::readPacketBatch(const QuicReceivedPacket* packets, int count,
                                  ExceptionSink* xsink) {
#ifdef DEBUG
    QuicClientStreamClosedGuard stream_closed_guard{dbg_stream_closed_};
#endif
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!conn_) {
        xsink->raiseException("QUIC-ERROR", "QUIC connection not initialized");
        return -1;
    }

    // data was received on the connection; see qore_socket_private::last_data_recv_us
    if (count > 0 && sock_) {
        sock_->markDataReceived();
    }
    bool any_read = false;
    for (int i = 0; i < count; ++i) {
        ngtcp2_pkt_info pi{};

        if (dropped_.load(std::memory_order_acquire) || fatal_error_.load(std::memory_order_acquire)
                || idle_closed_.load(std::memory_order_acquire)) {
            break;  // a dropped, fatally-errored or idle-closed connection processes no further packets
        }
        last_rx_ts_ = nowLocked();
        // guard ngtcp2_conn_read_pkt() just like readPacketLocked() so failed packet reads
        // cannot leave stale OpenSSL errors on the thread's error queue (qore#8271)
        QoreOpenSSLErrorClearer err_clearer;
        int rv;
#ifdef DEBUG
        bool hook_handled = false;
        // dbg_quic_drop_session_input(): the client's packets are lost, so nothing it sent is processed (qore#9520)
        if (is_server_ && qore_dbg_quic_drop_input_session.load(std::memory_order_acquire) == session_id_) {
            qore_dbg_quic_dropped_input.fetch_add(1, std::memory_order_acq_rel);
            rv = 0;
            hook_handled = true;
        } else if (auto hook = qore_dbg_quic_read_pkt_hook.load(std::memory_order_acquire)) {
            rv = hook(this, i, hook_handled);
        }
        if (!hook_handled) {
            rv = ngtcp2_conn_read_pkt(conn_, &packets[i].path, &pi,
                                      packets[i].data, packets[i].len, last_rx_ts_);
        }
#else
        rv = ngtcp2_conn_read_pkt(conn_, &packets[i].path, &pi,
                                  packets[i].data, packets[i].len, last_rx_ts_);
#endif
        if (rv != 0) {
            if (rv == NGTCP2_ERR_DRAINING || rv == NGTCP2_ERR_CLOSING) {
                // see readPacketLocked(): connection shutting down — no further packets processed or transmitted
                wakeSettingsWaiters();
                notifyStreamDrain();
                return 0;
            }
            // see readPacketLocked(): drop silently so the client's retransmitted Initial starts
            // a new connection; the session is reaped as closed without CONNECTION_CLOSE
            if (is_server_ && (rv == NGTCP2_ERR_RETRY || rv == NGTCP2_ERR_DROP_CONN)) {
                retry_requested_.store(rv == NGTCP2_ERR_RETRY, std::memory_order_release);
                dropped_.store(true, std::memory_order_release);
                wakeSettingsWaiters();
                notifyStreamDrain();
                xsink->raiseException("QUIC-DROP-CONN", "the client Initial does not start the ClientHello "
                    "(%s); dropping the connection without CONNECTION_CLOSE so the client retransmits",
                    ngtcp2_strerror(rv));
                return -1;
            }
            // Per ngtcp2 contract (ngtcp2.h: ngtcp2_conn_read_pkt), recoverable packet drops already return 0;
            // every other negative error (NGTCP2_ERR_CRYPTO, transport/protocol errors, and fatal errors
            // where ngtcp2_err_is_fatal(rv) is true) requires stopping immediately, recording the local
            // close error for writeConnectionClose(), and terminating the connection (qore#8355).
            recordLocalCloseErrorLocked(rv);
            if (ngtcp2_err_is_fatal(rv)) {
                fatal_error_.store(true, std::memory_order_release);
            }
            wakeSettingsWaiters();
            notifyStreamDrain();
            raiseReadErrorLocked(rv, xsink);
            return -1;
        }
        if (!is_server_) {
            noteReceivedDcidLocked(packets[i].data, packets[i].len);
        }
        any_read = true;
#ifdef DEBUG
        quic_test_count_rx(is_server_);
#endif
    }

    if (any_read) {
        // Signal pending write once for the entire batch
        pending_write_.store(true, std::memory_order_release);
#ifdef DEBUG
        // the packets can have acknowledged the data in flight (issue #7354)
        if (qore_dbg_quic_idle_waiters.load(std::memory_order_acquire)) {
            qore_dbg_quic_notify_idle_waiters();
        }
#endif
    }

    return 0;
}

int QuicSession::writePackets(QuicPacketBatch& packets, ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return writePacketsLocked(packets, xsink);
}

void QuicSession::accountStreamWrite(int64_t stream_id, ngtcp2_ssize ndatalen, int fin, const nghttp3_vec* vec,
        nghttp3_ssize sveccnt) {
    if (is_server_ || stream_id < 0 || ndatalen < 0) {
        return;
    }
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return;
    }
    it->second->tx_bytes += static_cast<uint64_t>(ndatalen);
    if (ndatalen > 0 && it->second->http_progress) {
        it->second->http_progress->note();
    }
    if (fin) {
        // ngtcp2 writes the FIN with the last of the stream data handed to it
        size_t total = 0;
        for (nghttp3_ssize i = 0; i < sveccnt; ++i) {
            total += vec[i].len;
        }
        if (static_cast<size_t>(ndatalen) == total) {
            if (!it->second->fin_written) {
                it->second->fin_written = true;
                it->second->fin_written_us = q_get_monotonic_us();
            }
        }
    }
}

void QuicSession::accountBodyWriteLocked(int64_t stream_id, ngtcp2_ssize ndatalen, const nghttp3_vec* vec,
        nghttp3_ssize sveccnt) {
    // every streamed body of a server is counted, also before the bounds are set or charge it, so that a body that
    // they charge later does not wait for data that was written before
    if (!is_server_ || stream_id < 0 || ndatalen <= 0) {
        return;
    }
    auto sit = streaming_body_data_.find(stream_id);
    if (sit == streaming_body_data_.end()) {
        return;
    }
    QuicStreamingBodyData& sbd = sit->second;
    // ngtcp2 wrote the first ndatalen bytes of the vectors that nghttp3 gave it for the stream; nghttp3 gives only
    // data that was not written before, and the content in them points into sent_bufs (h3ReadDataCallback()), while
    // the frame headers are nghttp3's own: only the bytes in sent_bufs are content.  The data not written yet is at
    // the end of sent_bufs, so they are searched from the end
    size_t left = static_cast<size_t>(ndatalen);
    for (nghttp3_ssize i = 0; i < sveccnt && left; ++i) {
        size_t n = std::min(vec[i].len, left);
        left -= n;
        const uint8_t* p = vec[i].base;
        for (auto bi = sbd.sent_bufs.rbegin(), be = sbd.sent_bufs.rend(); bi != be; ++bi) {
            if (p >= bi->data() && p < bi->data() + bi->size()) {
                sbd.written += n;
                break;
            }
        }
    }
    assert(sbd.written <= sbd.provided);
#ifdef DEBUG
    // a test can wait for the data written (dbg_quic_wait_stream_written(); qore#9650)
    if (qore_dbg_quic_written_waiters.load(std::memory_order_acquire)) {
        qore_dbg_quic_notify_written_waiters();
    }
#endif
    // the body stops waiting once all its data is written: the wait of the connection is closed out now, so that the
    // time until the next write or the client's acknowledgements is not charged (qore#9520)
    if (sbd.written >= sbd.provided && sbd.data.empty() && !bound_bodies_.empty()) {
        endSendRateWaitIfIdleUnlocked();
    }
}

void QuicSession::addWrittenPacketLocked(QuicPacketBatch& packets, size_t len, const ngtcp2_path& path) {
    // a client's datagrams are sent on its connected socket, which has one path
    if (is_server_ && path.remote.addrlen) {
        // the datagram is marked as one of the current path now, when it is written: the address that a sender has
        // for the connection can be older (see sendQuicPacketsBatch())
        const ngtcp2_path* cur = ngtcp2_conn_get_path2(conn_);
        bool current = cur->remote.addrlen == path.remote.addrlen
            && !memcmp(cur->remote.addr, path.remote.addr, path.remote.addrlen)
            && cur->local.addrlen == path.local.addrlen
            && (!path.local.addrlen || !memcmp(cur->local.addr, path.local.addr, path.local.addrlen));
        packets.addPacket(pkt_buf_, len, reinterpret_cast<const struct sockaddr*>(path.remote.addr),
            static_cast<socklen_t>(path.remote.addrlen), reinterpret_cast<const struct sockaddr*>(path.local.addr),
            static_cast<socklen_t>(path.local.addrlen), current);
    } else {
        packets.addPacket(pkt_buf_, len);
    }
}

void QuicSession::updateAddrsFromCurrentPathLocked() {
    const ngtcp2_path* cur = ngtcp2_conn_get_path2(conn_);
    if (cur->remote.addrlen > 0 && cur->remote.addrlen <= sizeof(remote_addr_)
            && (remote_addrlen_ != cur->remote.addrlen
                || memcmp(&remote_addr_, cur->remote.addr, cur->remote.addrlen) != 0)) {
        memcpy(&remote_addr_, cur->remote.addr, cur->remote.addrlen);
        remote_addrlen_ = cur->remote.addrlen;
        path_migrated_.store(true, std::memory_order_release);
        migration_gen_.fetch_add(1, std::memory_order_release);
        printd(2, "QuicSession::updateAddrsFromCurrentPathLocked(): remote address updated from the current path "
            "(session %lld)\n", (long long)session_id_);
    }
    if (cur->local.addrlen > 0 && cur->local.addrlen <= sizeof(local_addr_)
            && (local_addrlen_ != cur->local.addrlen
                || memcmp(&local_addr_, cur->local.addr, cur->local.addrlen) != 0)) {
        memcpy(&local_addr_, cur->local.addr, cur->local.addrlen);
        local_addrlen_ = cur->local.addrlen;
    }
}

int QuicSession::writePacketsLocked(QuicPacketBatch& packets, ExceptionSink* xsink) {
    if (!conn_) {
        xsink->raiseException("QUIC-ERROR", "QUIC connection not initialized");
        return -1;
    }

    ngtcp2_tstamp ts = nowLocked();
    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi{};
    int total_packets = 0;
    size_t total_bytes = 0;

    ASYNC_IO_TRACE("QuicSession::writePacketsLocked ENTER session=%lld max_data_left=%llu pending_write=%d streams_in_body=%zu\n",
        (long long)getSessionId(),
        (unsigned long long)(conn_ ? ngtcp2_conn_get_max_data_left(conn_) : 0),
        (int)pending_write_.load(std::memory_order_acquire),
        streaming_body_data_.size());

    // Safety limit: prevent unbounded looping if ngtcp2 never returns nwrite==0.
    // 4096 iterations is generous (covers large initial windows and GSO batches)
    // while catching any infinite-loop bugs.
    constexpr int MAX_WRITE_ITERATIONS = 4096;
    int iterations = 0;
    const size_t burst = std::min(QUIC_MAX_WRITE_BURST_BYTES, ngtcp2_conn_get_send_quantum2(conn_));
    const size_t max_packet = ngtcp2_conn_get_path_max_tx_udp_payload_size2(conn_);
    restoreLargeDatagramsLocked();

    for (;;) {
        // the streams whose streamed response broke its declared length are reset before more is written
        if (!pending_length_resets_.empty()) {
            applyLengthResetsLocked();
        }
        if (++iterations > MAX_WRITE_ITERATIONS) {
            xsink->raiseException("QUIC-WRITE-ERROR",
                "writePackets() exceeded %d iteration safety limit; "
                "possible infinite loop in ngtcp2 write cycle", MAX_WRITE_ITERATIONS);
            return -1;
        }

        // Leave the next datagram for the next batch if it would exceed ngtcp2's pacing quantum or the
        // receive-buffer limit. A fresh batch always has room for the path's maximum UDP payload.
        const size_t space = std::min(sizeof(pkt_buf_), burst - total_bytes);
        if (total_packets && space < max_packet) {
            ASYNC_IO_TRACE("QuicSession::writePacketsLocked BURST_CAP session=%lld total_packets=%d total_bytes=%zu\n",
                (long long)getSessionId(), total_packets, total_bytes);
            break;
        }
        int64_t stream_id = -1;
        int fin = 0;
        nghttp3_vec vec[16];
        nghttp3_ssize sveccnt = 0;

        // Ask HTTP/3 layer for data to send
        if (h3_conn_ && ngtcp2_conn_get_max_data_left(conn_)) {
            sveccnt = nghttp3_conn_writev_stream(h3_conn_, &stream_id, &fin,
                                                  vec, 16);
            if (sveccnt < 0) {
                xsink->raiseException("QUIC-HTTP3-ERROR",
                    "nghttp3_conn_writev_stream failed: %s",
                    nghttp3_strerror(static_cast<int>(sveccnt)));
                return -1;
            }
            if (sveccnt > 0 || stream_id >= 0) {
                // only the traces read it
                [[maybe_unused]] size_t vec_total = 0;
                for (nghttp3_ssize i = 0; i < sveccnt; ++i) {
                    vec_total += vec[i].len;
                }
                ASYNC_IO_TRACE("QuicSession::writePacketsLocked nghttp3_writev session=%lld stream_id=%lld fin=%d sveccnt=%d vec_total=%zu\n",
                    (long long)getSessionId(), (long long)stream_id, fin, (int)sveccnt, vec_total);
                printd(5, "writePacketsLocked() nghttp3_writev: stream_id=" QLLD " fin=%d sveccnt=%d vec_total=%d\n",
                    (int64)stream_id, fin, (int)sveccnt, (int)vec_total);
            }
        } else if (h3_conn_) {
            ASYNC_IO_TRACE("QuicSession::writePacketsLocked max_data_left=0 session=%lld (peer flow-control blocked)\n",
                (long long)getSessionId());
            printd(5, "writePacketsLocked() max_data_left=0, skipping nghttp3_conn_writev_stream\n");
        }

        // Use MORE flag only when there's actual stream data to coalesce;
        // when stream_id is -1 (no stream data), omit MORE so ngtcp2 flushes
        // any buffered data (including remembered FIN) into a packet
        uint32_t flags = 0;
        if (stream_id >= 0) {
            flags |= NGTCP2_WRITE_STREAM_FLAG_MORE;
        }
        if (fin) {
            flags |= NGTCP2_WRITE_STREAM_FLAG_FIN;
        }

        ngtcp2_ssize ndatalen = -1;
        ngtcp2_ssize nwrite = ngtcp2_conn_writev_stream(
            conn_, &ps.path, &pi, pkt_buf_, space,
            &ndatalen, flags, stream_id,
            reinterpret_cast<const ngtcp2_vec*>(vec),
            static_cast<size_t>(sveccnt), ts);

        if (nwrite < 0) {
            switch (nwrite) {
            case NGTCP2_ERR_STREAM_DATA_BLOCKED:
                assert(ndatalen == -1);
                ASYNC_IO_TRACE("QuicSession::writePacketsLocked STREAM_DATA_BLOCKED session=%lld stream_id=%lld\n",
                    (long long)getSessionId(), (long long)stream_id);
                printd(5, "writePacketsLocked() STREAM_DATA_BLOCKED stream_id=" QLLD "\n", (int64)stream_id);
#ifdef DEBUG
                if (!is_server_) {
                    qore_dbg_quic_client_stream_blocked(stream_id);
                }
#endif
                if (h3_conn_) {
                    nghttp3_conn_block_stream(h3_conn_, stream_id);
                }
                continue;
            case NGTCP2_ERR_STREAM_SHUT_WR:
                assert(ndatalen == -1);
                printd(5, "writePacketsLocked() STREAM_SHUT_WR stream_id=" QLLD "\n", (int64)stream_id);
                if (h3_conn_) {
                    nghttp3_conn_shutdown_stream_write(h3_conn_, stream_id);
                }
                // The peer asked us to stop sending (STOP_SENDING or RESET_STREAM).
                // Mark the stream so subsequent sendStreamData() calls raise a
                // typed QUIC-STREAM-RESET exception instead of silently queuing
                // more data that nghttp3 will now discard.  Without this, a
                // tight producer loop (e.g. DataStream-v1 retry-until-error) would
                // fill the staging buffer indefinitely without ever observing
                // the peer-initiated termination.
                {
                    auto sit = streams_.find(stream_id);
                    if (sit != streams_.end()) {
                        sit->second->peer_stop_sending = true;
                        // error code unknown at this point (ngtcp2 handled the
                        // incoming frame internally); leave peer_close_error_code
                        // at its default 0 — NGHTTP3_H3_REQUEST_CANCELLED style
                        // context is encoded in the response body the peer sent
                        // alongside the reset.
                        sit->second->state = QuicStreamState::Closed;
                    }
                }
                continue;
            case NGTCP2_ERR_WRITE_MORE:
                assert(ndatalen >= 0);
                printd(5, "writePacketsLocked() WRITE_MORE stream_id=" QLLD " ndatalen=%d\n",
                    (int64)stream_id, (int)ndatalen);
                if (h3_conn_) {
                    nghttp3_conn_add_write_offset(h3_conn_, stream_id,
                                                   static_cast<uint64_t>(ndatalen));
                }
                accountStreamWrite(stream_id, ndatalen, fin, vec, sveccnt);
                accountBodyWriteLocked(stream_id, ndatalen, vec, sveccnt);
                continue;
            case NGTCP2_ERR_CLOSING:
            case NGTCP2_ERR_DRAINING:
                // Connection is shutting down — no more packets can be written.
                // This is expected after idle timeout or peer-initiated close.
                pending_write_.store(false, std::memory_order_release);
                break;
            default:
                xsink->raiseException("QUIC-WRITE-ERROR",
                    "ngtcp2_conn_writev_stream failed: %s",
                    ngtcp2_strerror(static_cast<int>(nwrite)));
                return -1;
            }
            break; // closing or draining
        }

        if (ndatalen >= 0 && h3_conn_) {
            nghttp3_conn_add_write_offset(h3_conn_, stream_id,
                                           static_cast<uint64_t>(ndatalen));
        }
        accountStreamWrite(stream_id, ndatalen, fin, vec, sveccnt);
        accountBodyWriteLocked(stream_id, ndatalen, vec, sveccnt);

        if (nwrite == 0) {
            // No stream data to write — try sending queued datagrams (RFC 9221).  ngtcp2 also returns 0 for a datagram
            // that does not fit into a packet, so those are taken out first; otherwise the first of them would stop all
            // others.  A 0 below then means that nothing can be sent now (congestion, pacing or the amplification
            // limit), and the datagram waits
            setLargeDatagramsAsideLocked();
            if (!pending_datagrams_.empty()) {
                auto& [dgram_id, dgram_data] = pending_datagrams_.front();
                ngtcp2_vec datav;
                datav.base = dgram_data.data();
                datav.len = dgram_data.size();
                int accepted = 0;
                ngtcp2_ssize dg_nwrite = ngtcp2_conn_writev_datagram(
                    conn_, &ps.path, &pi, pkt_buf_, space,
                    &accepted, NGTCP2_WRITE_DATAGRAM_FLAG_NONE,
                    dgram_id, &datav, 1, ts);
                if (dg_nwrite < 0) {
                    if (dg_nwrite == NGTCP2_ERR_CLOSING || dg_nwrite == NGTCP2_ERR_DRAINING) {
                        pending_write_.store(false, std::memory_order_release);
                        break;
                    }
                    // Non-fatal datagram write error — skip this datagram
                    popPendingDatagramLocked();
                    continue;
                }
                if (accepted) {
                    popPendingDatagramLocked();
                }
                if (dg_nwrite > 0) {
                    addWrittenPacketLocked(packets, static_cast<size_t>(dg_nwrite), ps.path);
                    ++total_packets;
                    total_bytes += static_cast<size_t>(dg_nwrite);
                    continue;
                }
            }

            // a stream whose streamed response broke its declared length in this iteration is reset in this cycle:
            // the next iteration applies the reset and writes it; the session's next write cycle can come only when
            // the peer sends something, and a peer that has nothing in flight and waits for the response sends
            // nothing (issue #7354)
            if (!pending_length_resets_.empty()) {
                continue;
            }

            ASYNC_IO_TRACE("QuicSession::writePacketsLocked nwrite=0 session=%lld stream_id=%lld total_packets=%d bytes_cwnd_left=%llu pending_datagrams=%zu\n",
                (long long)getSessionId(), (long long)stream_id, total_packets,
                (unsigned long long)ngtcp2_conn_get_cwnd_left(conn_),
                pending_datagrams_.size());
            printd(5, "writePacketsLocked() nwrite=0 stream_id=" QLLD " total_packets=%d\n",
                (int64)stream_id, total_packets);
            // Only clear pending_write_ when there is genuinely nothing more
            // to write.  When stream_id >= 0, nghttp3 has queued stream data
            // but ngtcp2 cannot write it right now (congestion or flow control);
            // keep pending_write_ set so the next read cycle (ACKs that open
            // the congestion window) triggers another write attempt.
            // When stream_id < 0, no stream data is pending — clear the flag
            // to avoid busy-looping on POLLOUT.
            if (stream_id < 0 && pending_datagrams_.empty()) {
                pending_write_.store(false, std::memory_order_release);
#ifdef DEBUG
                // the session has nothing more to send (see dbg_quic_wait_all_idle())
                if (qore_dbg_quic_idle_waiters.load(std::memory_order_acquire)) {
                    qore_dbg_quic_notify_idle_waiters();
                }
#endif
            }
            break;
        }

        // Each ngtcp2_conn_writev_stream result is a separate QUIC packet
        // that must be sent as its own UDP datagram, to the path that ngtcp2 wrote it for
        addWrittenPacketLocked(packets, static_cast<size_t>(nwrite), ps.path);
        last_tx_ts_ = ts;
        ++total_packets;
        total_bytes += static_cast<size_t>(nwrite);
        printd(5, "writePacketsLocked() packet #%d: %d bytes, stream_id=" QLLD " ndatalen=%d\n",
            total_packets, (int)nwrite, (int64)stream_id, (int)ndatalen);

    }

    // a reset found in an iteration that ended the loop otherwise (a full batch, or a connection that is closing) is
    // sent with the next write
    if (!pending_length_resets_.empty()) {
        applyLengthResetsLocked();
        pending_write_.store(true, std::memory_order_release);
    }

    // the connection's addresses are those of its current path: ngtcp2 writes datagrams for other paths as well (a
    // PATH_CHALLENGE to a path being validated, a PATH_RESPONSE to a probe), which are sent to their own path (see
    // addWrittenPacketLocked()) and do not change them (qore#7847); the current path changes on a server's passive
    // migration, which this is the only place to see
    if (total_packets) {
        updateAddrsFromCurrentPathLocked();
    }

    // Account for the complete batch at its write timestamp, as ngtcp2_conn_write_aggregate_pkt() does.
    // Its pacing timer is then among the deadlines returned to the poll operation.
    if (total_packets) {
        ngtcp2_conn_update_pkt_tx_time(conn_, ts);
    }
    ASYNC_IO_TRACE("QuicSession::writePacketsLocked EXIT session=%lld total_packets=%d total_bytes=%zu iterations=%d pending_write=%d\n",
        (long long)getSessionId(), total_packets, total_bytes, iterations,
        (int)pending_write_.load(std::memory_order_acquire));
    return total_packets;
}

// ===== Timer Handling =====

ngtcp2_tstamp QuicSession::getExpiryLocked() const {
    if (!conn_) {
        return UINT64_MAX;
    }
    ngtcp2_tstamp expiry = ngtcp2_conn_get_expiry2(conn_);
    // the time by which the peer must show that it received a request (see setPeerResponseTimeout())
    ngtcp2_tstamp peer_response_deadline = peerResponseDeadlineLocked();
    if (peer_response_deadline && peer_response_deadline < expiry) {
        expiry = peer_response_deadline;
    }
    return expiry;
}

void QuicSession::setPeerResponseTimeout(uint64_t timeout_ns) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    peer_response_timeout_ns_ = std::min<uint64_t>(timeout_ns, local_idle_timeout_ns_);
}

void QuicSession::notePeerResponseWaitLocked(int64_t stream_id) {
    if (!is_server_ && peer_response_timeout_ns_) {
        peer_response_waits_.emplace(stream_id, nowLocked());
    }
}

ngtcp2_tstamp QuicSession::getExpiry() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    ngtcp2_tstamp expiry = getExpiryLocked();
    // the datagrams kept after ENOBUFS are sent again at their time (qore#7414)
    if (!unsent_.empty() && send_backoff_.retryAt() && send_backoff_.retryAt() < expiry) {
        expiry = send_backoff_.retryAt();
    }
    return expiry;
}

ngtcp2_tstamp QuicSession::getSendRetryAt() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return !unsent_.empty() && send_backoff_.retryAt() ? send_backoff_.retryAt() : UINT64_MAX;
}

QuicSendResult QuicSession::sendPackets(int fd, QuicPacketBatch& batch, const struct sockaddr* addr,
        socklen_t addrlen, const struct sockaddr* local_addr, socklen_t local_addrlen) {
    int batch_size = batch.size();
    // the backoff is read and set under the lock; the datagrams are sent without it, as they are only sent on the I/O
    // thread of the session's socket
    QuicSendBackoff backoff;
    {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        backoff = send_backoff_;
    }
    QuicSendResult rc = sendQuicPacketsKeepingUnsent(fd, batch, backoff, timestamp(), addr, addrlen, local_addr,
        local_addrlen);
    // the caller reads errno after an error
    int send_errno = errno;
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    send_backoff_ = backoff;
    if (batch.size() < batch_size) {
        // a datagram was sent: the end of a series of errors (see noteSendError())
        send_error_since_ = 0;
    }
    if (rc == QuicSendResult::Error) {
        batch.clear();
        errno = send_errno;
        return rc;
    }
    // processTimerAndWrite() took the datagrams kept before, so none are kept now; were any kept, those of this send
    // would follow them
    assert(unsent_.empty());
    if (unsent_.empty()) {
        unsent_.swap(batch);
    } else {
        for (int i = 0; i < batch.size(); ++i) {
            unsent_.addPacketFrom(batch, i);
        }
    }
    batch.clear();
    return rc;
}

void QuicSession::endFailed() {
    // isClosed() is true from here on, whether the connection could write its CONNECTION_CLOSE or not
    fatal_error_.store(true, std::memory_order_release);
    clearPendingWrite();
    markClosed();
}

bool QuicSession::noteSendError(int err, bool lost) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    ngtcp2_tstamp now = nowLocked();
    if (!send_error_since_) {
        send_error_since_ = now;
    }
    ngtcp2_duration limit = local_idle_timeout_ns_;
#ifdef DEBUG
    limit /= quic_test_send_limit_divisor.load();
#endif
    if (now - send_error_since_ >= limit) {
        // the caller logs the end of the session
        return true;
    }
    if (lost) {
        // a client of which only some datagrams are refused has a series of errors for each of them, so the time since
        // the last message counts, and not the series
        auto i = send_errors_logged_.find(err);
        if (i == send_errors_logged_.end() || now - i->second >= limit) {
            send_errors_logged_[err] = now;
            QoreString desc;
            q_strerror(desc, err);
            qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: cannot send to the client: %s; the datagrams "
                "are lost", (long long)session_id_, desc.c_str());
        }
    }
    return false;
}

int QuicSession::handleExpiryLocked(ExceptionSink* xsink) {
    if (!conn_) {
        xsink->raiseException("QUIC-ERROR", "QUIC connection not initialized");
        return -1;
    }

    // a request was submitted, and the peer has not shown for the peer response timeout that it received it: its
    // connection state is gone (see setPeerResponseTimeout()); the connection is closed as by its idle timer, which it
    // would otherwise wait for, with the cause recorded
    ngtcp2_tstamp peer_response_deadline = peerResponseDeadlineLocked();
    if (peer_response_deadline && nowLocked() >= peer_response_deadline) {
        printd(5, "QuicSession::handleExpiryLocked(): the peer did not show within %lld ms that it received the "
            "request of stream %lld (session %lld)\n", (long long)(peer_response_timeout_ns_ / 1000000),
            (long long)peer_response_waits_.begin()->first, (long long)session_id_);
        peer_response_waits_.clear();
        peer_unresponsive_.store(true, std::memory_order_release);
        closeIdleLocked();
        return 0;
    }

    int rv = ngtcp2_conn_handle_expiry(conn_, nowLocked());
    if (rv != 0) {
        if (rv == NGTCP2_ERR_IDLE_CLOSE) {
            // Idle timeout is a normal condition — the connection should be
            // closed gracefully without raising an exception.
            closeIdleLocked();
            return 0;
        }
        xsink->raiseException("QUIC-TIMER-ERROR", "ngtcp2_conn_handle_expiry failed: %s",
                              ngtcp2_strerror(rv));
        return -1;
    }

    // Timer expiry generates retransmission packets
    pending_write_.store(true, std::memory_order_release);

    // Re-evaluate keepalive: if a cooldown was armed when streams_ became
    // empty, this is the wakeup that lets us disable PINGs once the cooldown
    // deadline passes.  Without this hook, an idle session keeps sending
    // PINGs forever (the curl pattern explicitly disables keepalive when
    // idle to avoid this leak).  Cheap when no cooldown is active —
    // updateKeepAliveLocked() takes the streams-active branch and returns.
    if (keepalive_cooldown_until_) {
        updateKeepAliveLocked();
    }

    return 0;
}

void QuicSession::closeIdleLocked() {
    // Set idle_closed_ so isClosed() reports closed on the next check: ngtcp2 does NOT transition conn->state on
    // NGTCP2_ERR_IDLE_CLOSE (see ngtcp2_conn.c:11221), so ngtcp2_conn_in_{closing,draining}_period() both keep
    // returning false.  Without this flag the caller's isClosed() check would still return false and the UDP socket
    // would leak.
    idle_closed_.store(true, std::memory_order_release);
#ifdef DEBUG
    // dbg_quic_wait_session() (qore#9740)
    qore_dbg_quic_notify_idle_waiters();
#endif
    printd(5, "QuicSession::closeIdleLocked(): idle timeout (session %lld)\n", (long long)session_id_);
#if defined(DEBUG) || defined(DEBUG_ASYNC_IO)
    if (conn_) {
        ngtcp2_conn_info cinfo;
        ngtcp2_conn_get_conn_info(conn_, &cinfo);
        const ngtcp2_transport_params* rp = ngtcp2_conn_get_remote_transport_params2(conn_);
        ASYNC_IO_TRACE("QuicSession::closeIdleLocked IDLE_CLOSE session=%lld streams=%zu "
            "local_idle_ns=%llu peer_max_idle_ns=%llu pkt_sent=%llu pkt_recv=%llu "
            "pkt_lost=%llu ping_recv=%llu bytes_in_flight=%llu\n",
            static_cast<long long>(session_id_), streams_.size(),
            static_cast<unsigned long long>(local_idle_timeout_ns_),
            static_cast<unsigned long long>(rp ? rp->max_idle_timeout : 0),
            static_cast<unsigned long long>(cinfo.pkt_sent),
            static_cast<unsigned long long>(cinfo.pkt_recv),
            static_cast<unsigned long long>(cinfo.pkt_lost),
            static_cast<unsigned long long>(cinfo.ping_recv),
            static_cast<unsigned long long>(cinfo.bytes_in_flight));
    }
#endif
    // An idle close is a real close: it must have the same observable effects as an explicit teardown (except that the
    // data received before stays readable, see isLocallyClosed()), or threads parked on this session never wake.
    // idle_closed_ alone only feeds getCloseReason(); the closed_-based paths (waitForStreamDrain() returning -1,
    // stream data/drain waiters, datagram Queue sentinels) would keep reporting a live session forever.  That is what
    // parks an SSE producer in sendRawStringIntern() against a dead peer: its 1 MB stream buffer never drains, so
    // waitForStreamDrain() returns 1 (timed out) on every call instead of -1 (gone).  markClosed() takes
    // datagram_mutex_, before which mtx_ (held by the caller, recursive) is already ordered on the receive path; the
    // datagram Queues are released once mtx_ is (QuicSessionMutex::releaseUnlocked()).
    markClosed();
    // RFC 9000 Section 10.1: idle timeout is a silent close — no CONNECTION_CLOSE frame is sent.  Do NOT set
    // pending_write_ here; callers must observe isClosed() to tear the session down.
}

#ifdef DEBUG
//! the last value of QORE_QUIC_TEST_IDLE_CLOSE_AT_SUBMIT that closed a session, under its lock
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> quic_test_idle_close_lock_storage;
static std::mutex& quic_test_idle_close_lock = quic_test_idle_close_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> quic_test_idle_close_last_token_storage;
static std::string& quic_test_idle_close_last_token = quic_test_idle_close_last_token_storage.value;
// a leaf lock: its holder only compares and copies the string; a test process can fork (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkStdMutex> quic_test_idle_close_fork_handler(quic_test_idle_close_lock, QFLR_LEAF,
    "quic_test_idle_close_at_submit");

//! Test hook: idle-closes the session of the next client request submitted after QORE_QUIC_TEST_IDLE_CLOSE_AT_SUBMIT
//! got a new value, as if its idle timer had expired between connect and submit
/** It fires once per value, so that a request retried on a new connection finds it open; the variable is read on
    every call because tests scope it to one case in a shared test process.

    @return true if the session of the request is to be closed
*/
static bool quic_test_idle_close_at_submit() {
    QoreEnvironmentValue token_holder("QORE_QUIC_TEST_IDLE_CLOSE_AT_SUBMIT");
    const char* token = token_holder.c_str();
    if (!token || !*token) {
        return false;
    }
    std::lock_guard<std::mutex> lock(quic_test_idle_close_lock);
    if (quic_test_idle_close_last_token == token) {
        return false;
    }
    quic_test_idle_close_last_token = token;
    return true;
}

//! the last value of QORE_QUIC_TEST_UNRESPONSIVE_CLOSE_AT_SUBMIT that closed a session (guarded by
//! quic_test_idle_close_lock)
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> quic_test_unresponsive_close_last_token_storage;
static std::string& quic_test_unresponsive_close_last_token = quic_test_unresponsive_close_last_token_storage.value;

//! Test hook: closes the session of the next client request submitted after
//! QORE_QUIC_TEST_UNRESPONSIVE_CLOSE_AT_SUBMIT got a new value as unresponsive, as if the peer response timeout of an
//! earlier request had expired between connect and submit (see setPeerResponseTimeout())
/** It fires once per value, as quic_test_idle_close_at_submit() does.

    @return true if the session of the request is to be closed
*/
static bool quic_test_unresponsive_close_at_submit() {
    QoreEnvironmentValue token_holder("QORE_QUIC_TEST_UNRESPONSIVE_CLOSE_AT_SUBMIT");
    const char* token = token_holder.c_str();
    if (!token || !*token) {
        return false;
    }
    std::lock_guard<std::mutex> lock(quic_test_idle_close_lock);
    if (quic_test_unresponsive_close_last_token == token) {
        return false;
    }
    quic_test_unresponsive_close_last_token = token;
    return true;
}
#endif

bool QuicSession::refuseRequestOnClosedLocked(ExceptionSink* xsink) {
#ifdef DEBUG
    if (!idle_closed_.load(std::memory_order_acquire) && quic_test_idle_close_at_submit()) {
        closeIdleLocked();
    }
    if (!idle_closed_.load(std::memory_order_acquire) && quic_test_unresponsive_close_at_submit()) {
        // closed as handleExpiryLocked() closes a connection whose peer response timeout expired
        peer_unresponsive_.store(true, std::memory_order_release);
        closeIdleLocked();
    }
#endif
    // RFC 9000 section 10.1: a connection that has been idle for longer than its idle timeout is closed, and its
    // state discarded, whether or not the idle timer has run yet; a request submitted on it would never be sent, so
    // the timers that are due are run first, as the I/O thread runs them, which closes such a connection
    if (!idle_closed_.load(std::memory_order_acquire) && conn_) {
        ngtcp2_tstamp expiry = getExpiryLocked();
        if (expiry != UINT64_MAX && expiry <= nowLocked() && handleExpiryLocked(xsink) < 0) {
            return true;
        }
    }
    return raiseRequestCloseError(xsink);
}

bool QuicSession::raiseRequestCloseError(ExceptionSink* xsink) const {
    switch (getCloseReason()) {
        case CloseReason::Open:
            return false;
        case CloseReason::Idle:
            xsink->raiseException("HTTP3-IDLE-CLOSE", "QUIC connection closed by its idle timer before the "
                "request was sent; the request was not sent");
            break;
        case CloseReason::Unresponsive:
            xsink->raiseException("HTTP3-PEER-UNRESPONSIVE", "QUIC connection closed: the server did not "
                "acknowledge an earlier request (its connection state is gone, ex: it restarted); the request was "
                "not sent");
            break;
        case CloseReason::LocalClose:
            xsink->raiseException("HTTP3-LOCAL-CLOSE", "QUIC connection closed locally before the request was "
                "sent; the request was not sent");
            break;
        case CloseReason::PeerClose:
            // the peer's error tells a refused client certificate (a TLS alert) from other closes (qore#8896)
            xsink->raiseExceptionArg("HTTP3-PEER-CLOSE", getPeerTlsAlertArg(), "QUIC connection closed by the "
                "peer before the request was sent (%s); the request was not sent", describeCloseError().c_str());
            break;
        case CloseReason::StatelessReset:
            xsink->raiseException("HTTP3-STATELESS-RESET", "QUIC connection reset by the server (stateless reset): "
                "it has no state for the connection (ex: it restarted); the request was not sent");
            break;
    }
    return true;
}

int QuicSession::handleExpiry(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return handleExpiryLocked(xsink);
}

QuicTimerWriteResult QuicSession::processTimerAndWrite(QuicPacketBatch& packets,
                                                        ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    QuicTimerWriteResult result;

    // the datagrams that earlier sends did not send come first, so that they are sent before any written after them
    // (qore#7414)
    if (!unsent_.empty()) {
        result.kept = unsent_.size();
        if (packets.empty()) {
            packets.swap(unsent_);
        } else {
            for (int i = 0; i < packets.size(); ++i) {
                unsent_.addPacketFrom(packets, i);
            }
            packets.swap(unsent_);
            unsent_.clear();
        }
    }

#ifdef DEBUG
    // test hook: hold the extended-CONNECT response back so it coalesces with the first
    // tunnel write — see connect_response_hold_until_
    if (connect_response_hold_until_) {
        ngtcp2_tstamp hold_now = timestamp();
        if (hold_now < connect_response_hold_until_) {
            result.next_expiry = connect_response_hold_until_;
            return result;
        }
        connect_response_hold_until_ = 0;
    }
#endif

    last_write_attempt_ts_ = nowLocked();

    // Check and handle timer expiry (matches curl's pattern: handle once,
    // then re-check after writePacketsLocked flushes the result).
    ngtcp2_tstamp expiry = getExpiryLocked();
    if (expiry != UINT64_MAX) {
        ngtcp2_tstamp now = nowLocked();
        if (expiry <= now) {
            if (handleExpiryLocked(xsink) < 0) {
                result.error = true;
                return result;
            }
        }
    }

    // If handleExpiryLocked detected an idle close, skip writePacketsLocked —
    // per RFC 9000 Section 10.1 the idle close is silent, and ngtcp2 has already
    // stopped generating outbound packets for this connection.  Leave
    // next_expiry at UINT64_MAX so the controller's 1s fallback poll picks it
    // up quickly; the caller's next isClosed() check will see idle_closed_ and
    // tear the session down.
    if (idle_closed_.load(std::memory_order_acquire)) {
        pending_write_.store(false, std::memory_order_release);
        result.next_expiry = UINT64_MAX;
        return result;
    }

    // Generate outgoing packets
    if (writePacketsLocked(packets, xsink) < 0) {
        result.error = true;
        return result;
    }

    // Get next expiry for poll timeout computation
    result.next_expiry = getExpiryLocked();

    return result;
}

// ===== HTTP/3 Request/Response =====

static int quic_check_plain_connect(const char* method, const qore_http_header_pairs_t& headers,
        ExceptionSink* xsink) {
    // a CONNECT request that is not an extended CONNECT has only the ":method" and ":authority" pseudo-headers, with
    // the target in ":authority" (RFC 9114 section 4.4); the request built here would have the pseudo-headers of
    // another request, which a server rejects as malformed, so it is refused before it is sent (qore#9089; support
    // for it is qore#9133)
    if (!method || strcmp(method, "CONNECT")) {
        return 0;
    }
    const std::string* protocol = qore_find_http_header(headers, ":protocol");
    if (protocol && !protocol->empty()) {
        return 0;
    }
    xsink->raiseException("HTTP3-CONNECT-UNSUPPORTED", "a CONNECT request without a \":protocol\" pseudo-header "
        "(that is not an extended CONNECT request) cannot be sent on an HTTP/3 connection; the request was not sent");
    return -1;
}

int64_t QuicSession::submitRequest(const char* method, const char* path,
                                   const qore_http_header_pairs_t& headers,
                                   const void* body, size_t body_len, ExceptionSink* xsink) {
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, true, xsink)) {
        return -1;
    }
    // the pseudo-headers of the request are built here, and others are not sent: an extended CONNECT request
    // (RFC 9220) without its :protocol would be a malformed CONNECT (RFC 9114 section 4.4)
    {
        const std::string* protocol = qore_find_http_header(headers, ":protocol");
        if (protocol && !protocol->empty()) {
            xsink->raiseException("HTTP3-REQUEST-ERROR", "an extended CONNECT request (RFC 9220, with a "
                "\":protocol\" pseudo-header) must be made as a streaming request; the request was not sent");
            return -1;
        }
    }
    if (quic_check_plain_connect(method, headers, xsink)) {
        return -1;
    }
    // Build header name-value pairs OUTSIDE the lock (reserve to avoid
    // reallocations: 4 pseudo-headers + user headers).
    //
    // LIFETIME: nghttp3_nv holds raw pointers into the local variables below
    // (authority, lower_keys, method, path, and headers values).  All are
    // function-scoped and live until nghttp3_conn_submit_request() returns,
    // which copies the data internally.  Do NOT move nva usage past the
    // lifetime of these locals.
    std::vector<nghttp3_nv> nva;
    nva.reserve(headers.size() + 4);
    auto add_nv = [&nva](const char* name, size_t namelen,
                          const char* value, size_t valuelen) {
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)),
            namelen, valuelen, NGHTTP3_NV_FLAG_NONE
        });
    };

    // the request target, by the rule for every HTTP client request (qore#9089): ":path" is in origin-form (RFC 9114
    // section 4.3.1), with a leading '/' prefixed if missing, except "*" for OPTIONS; every CONNECT request is refused
    // above (an extended CONNECT is a streaming request, and a plain CONNECT is not supported)
    std::string path_norm;
    QoreHttpTargetForm target_form;
    path = qore_http_request_target(method, path, path_norm, target_form);

    // Pseudo-headers
    add_nv(":method", 7, method, strlen(method));
    add_nv(":path", 5, path, strlen(path));
    add_nv(":scheme", 7, "https", 5);

    // Authority from headers or fallback to stored host:port
    std::string authority;
    if (const std::string* auth_val = qore_find_http_header(headers, "host")) {
        authority = *auth_val;
    } else if (!host_.empty()) {
        // an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1, RFC 3986 section 3.2.2; qore#8645)
        authority = qore_url_authority(host_, port_ != 443 ? port_ : 0);
    }
    if (!authority.empty()) {
        add_nv(":authority", 10, authority.c_str(), authority.size());
    }

    // Regular headers (HTTP/3 requires lowercase header names and prohibits
    // hop-by-hop headers from HTTP/1.x per RFC 9114 Section 4.2)
    std::vector<std::string> lower_keys;
    lower_keys.reserve(headers.size());
    bool has_content_length = false;
    for (const auto& h : headers) {
        if (h.first.empty() || h.first[0] == ':' || qore_ascii_strcasecmp(h.first.c_str(), "host") == 0) {
            continue;
        }
        std::string lower_key = h.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        // Skip HTTP/1.x hop-by-hop headers forbidden in HTTP/3
        if (h3_forbidden_headers.count(lower_key)) {
            continue;
        }
        if (lower_key == "content-length") {
            has_content_length = true;
        }
        lower_keys.push_back(std::move(lower_key));
        add_nv(lower_keys.back().c_str(), lower_keys.back().size(),
                h.second.c_str(), h.second.size());
    }

    // Match the HTTP/1.x request semantics from qore#4983: send an exact
    // length for methods that can carry a body, including zero for a bodyless
    // POST, while leaving bodyless GET, HEAD, and TRACE requests without the
    // header.  Streaming HTTP/3 requests use a separate submission path.
    std::string content_length;
    if (!has_content_length && (body_len > 0 || (qore_ascii_strcasecmp(method, "GET")
            && qore_ascii_strcasecmp(method, "HEAD") && qore_ascii_strcasecmp(method, "TRACE")))) {
        content_length = std::to_string(body_len);
        add_nv("content-length", 14, content_length.c_str(), content_length.size());
    }

    // Set up body data reader
    nghttp3_data_reader dr;
    nghttp3_data_reader* drp = nullptr;
    if (body && body_len > 0) {
        dr.read_data = h3ReadDataCallback;
        drp = &dr;
    }

    // Lock only for ngtcp2/nghttp3 API calls and state mutations
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }
    if (refuseRequestOnClosedLocked(xsink)) {
        return -1;
    }

    // Open a new bidirectional stream
    int64_t stream_id;
    int rv = ngtcp2_conn_open_bidi_stream(conn_, &stream_id, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-ERROR", "failed to open bidi stream: %s",
                              ngtcp2_strerror(rv));
        return -1;
    }
    noteBidiStreamOpenLocked(stream_id);

    // Guard: ngtcp2 assigns unique stream IDs, so this should never collide
    // with an in-flight request's body data (matches the pattern in submitResponse())
    assert(!body_data_.count(stream_id));

    // Copy body into owned storage (must be under lock since body_data_ is shared)
    if (body && body_len > 0) {
        auto bp = static_cast<const uint8_t*>(body);
        body_data_[stream_id] = {std::vector<uint8_t>(bp, bp + body_len), 0};
    }

    rv = nghttp3_conn_submit_request(h3_conn_, stream_id, nva.data(), nva.size(),
                                     drp, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "nghttp3_conn_submit_request failed: %s",
                              nghttp3_strerror(rv));
        body_data_.erase(stream_id);
        // Shut down the orphaned bidi stream so it doesn't consume a stream slot
        ngtcp2_conn_shutdown_stream_write(conn_, 0, stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        return -1;
    }

    // Create stream info
    auto* stream = getOrCreateStream(stream_id);
    stream->method = method;
    stream->path = path;
    stream->state = QuicStreamState::Open;
    noteApplicationStreamLocked(stream_id);
    notePeerResponseWaitLocked(stream_id);

    // Signal that there's data to write
    pending_write_.store(true, std::memory_order_release);

    return stream_id;
}

int64_t QuicSession::submitRequestStreaming(const char* method, const char* path,
                                            const qore_http_header_pairs_t& headers,
                                            ExceptionSink* xsink) {
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, true, xsink)) {
        return -1;
    }
    if (quic_check_plain_connect(method, headers, xsink)) {
        return -1;
    }
    // Build header name-value pairs OUTSIDE the lock (same pattern as submitRequest)
    std::vector<nghttp3_nv> nva;
    nva.reserve(headers.size() + 4);
    auto add_nv = [&nva](const char* name, size_t namelen,
                          const char* value, size_t valuelen) {
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)),
            namelen, valuelen, NGHTTP3_NV_FLAG_NONE
        });
    };

    // the request target, by the rule for every HTTP client request (qore#9089): ":path" is in origin-form, with a
    // leading '/' prefixed if missing, except "*" for OPTIONS; a CONNECT request here is an extended CONNECT request
    // (RFC 9220: with a ":protocol" pseudo-header), as a plain CONNECT is refused above
    std::string path_norm;
    QoreHttpTargetForm target_form;
    {
        const std::string* protocol = qore_find_http_header(headers, ":protocol");
        path = qore_http_request_target(method, path, path_norm, target_form, protocol && !protocol->empty());
    }

    // Pseudo-headers
    add_nv(":method", 7, method, strlen(method));
    add_nv(":path", 5, path, strlen(path));
    add_nv(":scheme", 7, "https", 5);

    // Authority from headers or fallback to stored host:port
    std::string authority;
    if (const std::string* auth_val = qore_find_http_header(headers, "host")) {
        authority = *auth_val;
    } else if (!host_.empty()) {
        // an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1, RFC 3986 section 3.2.2; qore#8645)
        authority = qore_url_authority(host_, port_ != 443 ? port_ : 0);
    }
    if (!authority.empty()) {
        add_nv(":authority", 10, authority.c_str(), authority.size());
    }

    // RFC 9220: if :protocol is in headers, include it as a pseudo-header
    // (extended CONNECT for WebSocket, A2A, etc.)
    const std::string* proto_val = qore_find_http_header(headers, ":protocol");
    if (proto_val && !proto_val->empty()) {
        add_nv(":protocol", 9, proto_val->c_str(), proto_val->size());
    }

    // Regular headers (same filtering as submitRequest)
    std::vector<std::string> lower_keys;
    lower_keys.reserve(headers.size());
    for (const auto& h : headers) {
        if (h.first.empty() || h.first[0] == ':' || qore_ascii_strcasecmp(h.first.c_str(), "host") == 0) {
            continue;
        }
        std::string lower_key = h.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        if (h3_forbidden_headers.count(lower_key)) {
            continue;
        }
        lower_keys.push_back(std::move(lower_key));
        add_nv(lower_keys.back().c_str(), lower_keys.back().size(),
                h.second.c_str(), h.second.size());
    }

    // Always set up deferred data reader (body data will arrive via sendStreamData)
    nghttp3_data_reader dr;
    dr.read_data = h3ReadDataCallback;

    // Lock only for ngtcp2/nghttp3 API calls and state mutations
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }
    if (refuseRequestOnClosedLocked(xsink)) {
        return -1;
    }
    // RFC 9220: an extended CONNECT request only when the server advertised support for it; after the check of a
    // closed connection, whose error (HTTP3-PEER-CLOSE, ...) tells the caller that the request can be repeated on a
    // new connection
    if (proto_val && !proto_val->empty() && checkExtendedConnectAllowed(xsink)) {
        return -1;
    }

    // Open a new bidirectional stream
    int64_t stream_id;
    int rv = ngtcp2_conn_open_bidi_stream(conn_, &stream_id, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-ERROR", "failed to open bidi stream: %s",
                              ngtcp2_strerror(rv));
        return -1;
    }
    noteBidiStreamOpenLocked(stream_id);

    // Set up empty streaming body data with deferred=true — the h3ReadDataCallback
    // will return NGHTTP3_ERR_WOULDBLOCK until data is provided via sendStreamData()
    streaming_body_data_[stream_id] = QuicStreamingBodyData{};
    streaming_body_data_[stream_id].deferred = true;

    rv = nghttp3_conn_submit_request(h3_conn_, stream_id, nva.data(), nva.size(),
                                     &dr, nullptr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "nghttp3_conn_submit_request failed: %s",
                              nghttp3_strerror(rv));
        streaming_body_data_.erase(stream_id);
        ngtcp2_conn_shutdown_stream_write(conn_, 0, stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        return -1;
    }

    // Create stream info
    auto* stream = getOrCreateStream(stream_id);
    stream->method = method;
    stream->path = path;
    stream->state = QuicStreamState::Open;

    // RFC 9220: mark extended CONNECT streams as connect tunnels
    if (proto_val && !proto_val->empty()
            && strcmp(method, "CONNECT") == 0) {
        stream->is_connect = true;
        stream->connect_protocol = *proto_val;
        stream->connect_tunnel_active = true;
    }
    noteApplicationStreamLocked(stream_id);
    notePeerResponseWaitLocked(stream_id);

    // Signal that there's data to write (headers)
    pending_write_.store(true, std::memory_order_release);

    return stream_id;
}

int QuicSession::submitTrailers(int64_t stream_id, const qore_http_header_pairs_t& trailers,
                                ExceptionSink* xsink) {
    // a trailer section with a field that cannot be in one is refused before anything is sent: an intermediary that
    // writes it to an HTTP/1.1 message would write a CR or LF in a value, or a name that is not a token, as given
    for (const auto& t : trailers) {
        if (q_check_http_trailer_field(t.first.c_str(), t.first.size(), t.second.c_str(), t.second.size(),
                "HTTP-HEADER-ERROR", xsink)) {
            return -1;
        }
    }
    // Build trailer name-value pairs OUTSIDE the lock
    std::vector<nghttp3_nv> nva;
    nva.reserve(trailers.size());
    std::vector<std::string> lower_keys;
    lower_keys.reserve(trailers.size());
    for (const auto& t : trailers) {
        if (t.first.empty() || t.first[0] == ':') {
            continue;
        }
        std::string lower_key = t.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        lower_keys.push_back(std::move(lower_key));
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(lower_keys.back().c_str())),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(t.second.c_str())),
            lower_keys.back().size(), t.second.size(), NGHTTP3_NV_FLAG_NONE
        });
    }

    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }

    // Check locally_cancelled BEFORE peer_reset_streams_ so a peer's response to our cancelStream() does not flip
    // the error from QUIC-STREAM-CLOSED to QUIC-STREAM-RESET (qore#9829).
    auto it = streaming_body_data_.find(stream_id);
    if (locally_cancelled_streams_.count(stream_id) || isCancelledServerTunnelLocked(stream_id)
            || (it != streaming_body_data_.end() && it->second.locally_cancelled)) {
        if (closed_.load(std::memory_order_acquire) || isClosed()) {
            return sendOnClosedConnection(stream_id, xsink);
        }
        xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send trailers on stream %" PRId64 ": the stream is closed",
            stream_id);
        return -1;
    }

    // trailers are sent on the stream as its data is, so a stream that the peer reset or stopped reading reports it
    // as sendStreamData() does: QUIC-STREAM-RESET for a reset with an error, QUIC-STREAM-CLOSED for a stream that
    // the peer closed for sending without an error, as with STOP_SENDING(H3_NO_ERROR) after its complete response
    // (RFC 9114 section 4.1.2); the stream can be gone from nghttp3 then, which failed with ERR_STREAM_NOT_FOUND
    // (issue #8113)
    {
        auto pit = peer_reset_streams_.find(stream_id);
        if (pit != peer_reset_streams_.end() && pit->second != NGHTTP3_H3_NO_ERROR) {
            xsink->raiseException("QUIC-STREAM-RESET", "stream %" PRId64 " was reset by peer (error code %" PRIu64
                ")", stream_id, pit->second);
            return -1;
        }
        auto sit = streams_.find(stream_id);
        if (pit != peer_reset_streams_.end() || (sit != streams_.end() && sit->second->peer_stop_sending)) {
            xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send trailers on stream %" PRId64 ": the stream is "
                "closed", stream_id);
            return -1;
        }
    }

    // Signal EOF on the streaming body data so the data reader callback
    // returns 0 bytes with EOF flag, then submit trailers
    if (it != streaming_body_data_.end()) {
        it->second.eof = true;
        // Resume the data reader if it was deferred, so it can signal EOF
        if (it->second.deferred) {
            nghttp3_conn_resume_stream(h3_conn_, stream_id);
        }
    }

    int rv = nghttp3_conn_submit_trailers(h3_conn_, stream_id, nva.data(), nva.size());
    if (rv == NGHTTP3_ERR_STREAM_NOT_FOUND && isClosedStreamLocked(stream_id)) {
        xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send trailers on stream %" PRId64 ": the stream is closed",
            stream_id);
        return -1;
    }
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "nghttp3_conn_submit_trailers failed: %s",
                              nghttp3_strerror(rv));
        return -1;
    }

    pending_write_.store(true, std::memory_order_release);
    updateKeepAliveAfterStreamStateChangeLocked();
    return 0;
}

//! Raises an exception and returns -1 if a status is not one of a final response (qoretechnologies/qore#7212, #7222)
/** An informational (1xx) status is never a final response: a 101 on an HTTP/2 or HTTP/3 stream is malformed and makes
    the peer fail the stream or the whole connection, with the other streams on it, and another 1xx leaves the peer
    waiting for the final response; refused here, at the lowest layer, so that no path of the server can send one
*/
static int h3_check_final_status(int status_code, const char* err, ExceptionSink* xsink) {
    if (status_code < 200 || status_code > 599) {
        xsink->raiseException(err, "the status of a final response must be between 200 and 599; got %d%s",
            status_code, (status_code >= 100 && status_code < 200)
                ? " (an informational status is not a final response)" : "");
        return -1;
    }
    return 0;
}


int QuicSession::submitResponse(int64_t stream_id, int status_code,
                                const qore_http_header_pairs_t& headers,
                                const void* body, size_t body_len, ExceptionSink* xsink) {
    if (h3_check_final_status(status_code, "QUIC-HTTP3-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    // Build header name-value pairs OUTSIDE the lock (reserve to avoid
    // reallocations: 1 status pseudo-header + user headers).
    //
    // LIFETIME: nghttp3_nv holds raw pointers into the local variables below
    // (status_str, lower_keys, and headers values).  All are function-scoped
    // and live until nghttp3_conn_submit_response() returns, which copies the
    // data internally.  Do NOT move nva usage past the lifetime of these locals.
    std::vector<nghttp3_nv> nva;
    nva.reserve(headers.size() + 1);
    auto add_nv = [&nva](const char* name, size_t namelen,
                          const char* value, size_t valuelen) {
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)),
            namelen, valuelen, NGHTTP3_NV_FLAG_NONE
        });
    };

    // Status pseudo-header
    std::string status_str = std::to_string(status_code);
    add_nv(":status", 7, status_str.c_str(), status_str.size());

    // Regular headers (HTTP/3 requires lowercase header names and prohibits
    // hop-by-hop headers from HTTP/1.x per RFC 9114 Section 4.2)
    std::vector<std::string> lower_keys;
    lower_keys.reserve(headers.size());
    for (const auto& h : headers) {
        if (h.first.empty() || h.first[0] == ':') {
            continue;
        }
        std::string lower_key = h.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        // Skip HTTP/1.x hop-by-hop headers forbidden in HTTP/3
        if (isForbiddenResponseHeader(lower_key)) {
            continue;
        }
        lower_keys.push_back(std::move(lower_key));
        add_nv(lower_keys.back().c_str(), lower_keys.back().size(),
                h.second.c_str(), h.second.size());
    }

    // Set up body data reader
    nghttp3_data_reader dr;
    nghttp3_data_reader* drp = nullptr;
    if (body && body_len > 0) {
        dr.read_data = h3ReadDataCallback;
        drp = &dr;
    }

    // Lock only for nghttp3 API calls and state mutations
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }

    // a stream that closed before its response, as when the client reset it at the deadline of its request while the
    // handler still ran: the client takes no response on it, and nghttp3, which released the stream when it closed,
    // refuses it with NGHTTP3_ERR_STREAM_NOT_FOUND; the response is not sent, as with HTTP/2 (qore#7803)
    if (isClosedStreamLocked(stream_id)) {
        ASYNC_IO_TRACE("QuicSession::submitResponse CLOSED session=%lld stream_id=%lld\n",
            (long long)getSessionId(), (long long)stream_id);
        printd(5, "QuicSession::submitResponse() stream_id=" QLLD " closed before the response (%s); not sent\n",
            (int64)stream_id, describeClosedStreamLocked(stream_id).c_str());
#ifdef DEBUG
        // counted for dbg_quic_responses_on_closed_streams(), which only a debug build has
        qore_dbg_quic_responses_on_closed_streams.fetch_add(1, std::memory_order_release);
#endif
        return 0;
    }

    // Guard against a second response on the stream, streamed or not, with or without a body: a second HEADERS
    // frame is a malformed message (qoretechnologies/qore#7212), and a second body would overwrite body_data_ while
    // nghttp3 may still hold pointers to the previous one
    if (responseSubmittedLocked(stream_id)) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "response already submitted for stream %" PRId64, stream_id);
        return -1;
    }

    // the server never sends a response that the client's HTTP/3 layer rejects as malformed: the client would close
    // the connection with the other streams on it (qoretechnologies/qore#7212; see QoreHttpResponseBodyRule)
    {
        std::string method = streamMethodLocked(stream_id);
        QoreHttpResponseBodyRule rule(status_code, method.c_str());
        for (const auto& h : headers) {
            rule.add(h.first.data(), h.first.size(), h.second.data(), h.second.size());
        }
        std::string err = rule.check(body && body_len ? static_cast<int64>(body_len) : 0);
        if (!err.empty()) {
            xsink->raiseException("QUIC-HTTP3-ERROR", "%s", err.c_str());
            return -1;
        }
        // a response without content sends no body, as with HTTP/1.1
        if (rule.noBody()) {
            body_len = 0;
            drp = nullptr;
        }
    }

    // Copy body into owned storage (must be under lock since body_data_ is shared)
    if (body && body_len > 0) {
        auto bp = static_cast<const uint8_t*>(body);
        body_data_[stream_id] = {std::vector<uint8_t>(bp, bp + body_len), 0};
    }

    int rv = quic_submit_response(h3_conn_, stream_id, nva.data(), nva.size(), drp);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "nghttp3_conn_submit_response failed: %s",
                              nghttp3_strerror(rv));
        body_data_.erase(stream_id);
        return -1;
    }
    responded_streams_.insert(stream_id);
    // a complete response to an extended CONNECT request rejects it (an accepted tunnel is answered by
    // submitConnectResponse()): the client has nothing left to send on the stream, so if it has not ended its half,
    // it is asked to stop sending, as for a request whose response the server gave before it read the request to its
    // end (RFC 9114 section 4.1.2; qore#7786)
    if (is_server_) {
        auto sit = streams_.find(stream_id);
        if (sit != streams_.end() && sit->second->is_connect && !sit->second->body_complete) {
            stopReadingStreamLocked(stream_id);
        }
    }
    // a buffered body is charged to its client until the client has acknowledged it, as a pumped one (qore#7653)
    if (drp) {
        addBoundBody(stream_id, body_len);
    }

    // Signal that there's data to write
    pending_write_.store(true, std::memory_order_release);
    updateKeepAliveAfterStreamStateChangeLocked();

    return 0;
}

int QuicSession::submitResponseStreaming(int64_t stream_id, int status_code,
                                          const qore_http_header_pairs_t& headers,
                                          ExceptionSink* xsink) {
    if (h3_check_final_status(status_code, "QUIC-HTTP3-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    // Build header name-value pairs OUTSIDE the lock (same pattern as submitResponse)
    std::vector<nghttp3_nv> nva;
    nva.reserve(headers.size() + 1);
    auto add_nv = [&nva](const char* name, size_t namelen,
                          const char* value, size_t valuelen) {
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)),
            namelen, valuelen, NGHTTP3_NV_FLAG_NONE
        });
    };

    // Status pseudo-header
    std::string status_str = std::to_string(status_code);
    add_nv(":status", 7, status_str.c_str(), status_str.size());

    // Regular headers (same filtering as submitResponse)
    std::vector<std::string> lower_keys;
    lower_keys.reserve(headers.size());
    for (const auto& h : headers) {
        if (h.first.empty() || h.first[0] == ':') {
            continue;
        }
        std::string lower_key = h.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        if (isForbiddenResponseHeader(lower_key)) {
            continue;
        }
        lower_keys.push_back(std::move(lower_key));
        add_nv(lower_keys.back().c_str(), lower_keys.back().size(),
                h.second.c_str(), h.second.size());
    }

    // Always set up data reader (streaming will provide data via sendStreamData)
    nghttp3_data_reader dr;
    dr.read_data = h3ReadDataCallback;

    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }

    // a stream that closed before its response (see submitResponse()) is reported as a send on it is
    // (sendStreamData()): nothing is staged for it, such as the body data or InputStream that would follow the
    // headers, which a closed stream would never release (qore#7803)
    if (isClosedStreamLocked(stream_id)) {
        xsink->raiseException("QUIC-STREAM-CLOSED", "cannot submit the response on stream %" PRId64 ": the stream "
            "closed before the response (%s)", stream_id, describeClosedStreamLocked(stream_id).c_str());
#ifdef DEBUG
        // counted for dbg_quic_responses_on_closed_streams(), which only a debug build has
        qore_dbg_quic_responses_on_closed_streams.fetch_add(1, std::memory_order_release);
#endif
        return -1;
    }

    // Guard against double submit for the same stream
    if (responseSubmittedLocked(stream_id)) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "response already submitted for stream %" PRId64, stream_id);
        return -1;
    }

    // the server never sends a response that the client's HTTP/3 layer rejects as malformed (qoretechnologies/qore#7212;
    // see QoreHttpResponseBodyRule): the length of the streamed content is enforced by h3ReadDataCallback()
    std::string method = streamMethodLocked(stream_id);
    QoreHttpResponseBodyRule rule(status_code, method.c_str());
    for (const auto& h : headers) {
        rule.add(h.first.data(), h.first.size(), h.second.data(), h.second.size());
    }
    std::string rule_err = rule.check(-1);
    if (!rule_err.empty()) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "%s", rule_err.c_str());
        return -1;
    }

    // Create empty streaming body data entry in deferred state
    auto& sbd = streaming_body_data_[stream_id];
    sbd = QuicStreamingBodyData{};
    sbd.deferred = true;
    sbd.no_body = rule.noBody();
    sbd.content_length = rule.streamLength();

    int rv = quic_submit_response(h3_conn_, stream_id, nva.data(), nva.size(), &dr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "nghttp3_conn_submit_response failed: %s",
                              nghttp3_strerror(rv));
        streaming_body_data_.erase(stream_id);
        return -1;
    }
    responded_streams_.insert(stream_id);

    // Signal that there's data to write (HEADERS frame)
    pending_write_.store(true, std::memory_order_release);
    updateKeepAliveAfterStreamStateChangeLocked();

    printd(5, "QuicSession::submitResponseStreaming() stream_id=" QLLD " status=%d - streaming_body_data_ entry created\n",
        (int64)stream_id, status_code);
    return 0;
}

int QuicSession::sendOnClosedStream(int64_t stream_id, size_t len, bool end_stream, ExceptionSink* xsink) {
    printd(2, "QuicSession::sendStreamData() stream " QLLD " closed for sending without an error: len=%zu "
        "end_stream=%d\n", (int64)stream_id, len, end_stream ? 1 : 0);
    if (!len && end_stream) {
        // the send side of the stream is already closed; a half-close has nothing to do
        return 0;
    }
    xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send data on stream %" PRId64 ": the stream is closed",
        stream_id);
    return -1;
}

int QuicSession::sendOnClosedConnection(int64_t stream_id, ExceptionSink* xsink) {
    CloseReason reason = getCloseReason();
    printd(2, "QuicSession::sendStreamData() stream " QLLD ": the send buffer is full on a closed connection (%s)\n",
        (int64)stream_id, getCloseReasonName(reason));
    // closed_ without a close cause: the session was closed locally without a CONNECTION_CLOSE written, or released
    // from its socket (markClosed())
    xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send data on stream %" PRId64 ": the QUIC connection is "
        "closed (%s); the data was not sent", stream_id,
        reason == CloseReason::Open ? "closed locally" : getCloseReasonName(reason));
    return -1;
}

int QuicSession::sendStreamData(int64_t stream_id, const void* data, size_t len,
                                 bool end_stream, ExceptionSink* xsink, bool ignore_limit) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    // Check locally_cancelled BEFORE peer_reset_streams_ so a peer's response to our cancelStream() does not flip
    // the error from QUIC-STREAM-CLOSED to QUIC-STREAM-RESET, and so further writes end immediately instead of
    // staging data or re-entering send-rate tracking (qore#9829).
    auto it = streaming_body_data_.find(stream_id);
    // Backpressure (see below): the data would take the staged data over the limit of the stream.  A WebSocket control
    // frame of the frame state is staged past the limit (sendStreamControlFrame()).
    bool over_limit = false;
    if (it != streaming_body_data_.end() && !ignore_limit && data && len > 0) {
        const QuicStreamingBodyData& sbd = it->second;
        over_limit = sbd.send_limit
            ? (!sbd.data.empty() && sbd.data.size() + len > sbd.send_limit)
            : sbd.data.size() > QUIC_MAX_STREAM_BODY;
    }
    // A send that was refused for a full buffer before the I/O thread cancelled the stream
    // (cancelStreamOnIoThreadLocked()) can still be waiting, and is made again after each of its waits: it is refused
    // as before, so that it ends with its own error (STREAM-SEND-TIMEOUT), until the stream or the connection has
    // closed (qore#9740).
    // A cancelled server tunnel that has been released already is not in locally_cancelled_streams_ any more.
    if ((locally_cancelled_streams_.count(stream_id) || isCancelledServerTunnelLocked(stream_id)
            || (it != streaming_body_data_.end()
                && (it->second.locally_cancelled || it->second.engine_cancelled)))
            && !(over_limit && it->second.engine_cancelled && it->second.send_refused)) {
        // The close of the connection wins over a stream reset/cancel (qore#8432).
        if (len && (closed_.load(std::memory_order_acquire) || isClosed())) {
            return sendOnClosedConnection(stream_id, xsink);
        }
        return sendOnClosedStream(stream_id, len, end_stream, xsink);
    }

    // If the peer reset the stream with an error (RESET_STREAM, or a close carrying an application error code),
    // surface a typed exception rather than silently appending to a staging buffer that nghttp3 will discard —
    // this is what lets producer loops break out of an otherwise infinite send.  The standalone
    // peer_reset_streams_ map outlives the streams_ entry, which streamCloseCallback() erases.  Mirrors
    // Http2Session::sendStreamData()'s reset check.
    {
        auto pit = peer_reset_streams_.find(stream_id);
        if (pit != peer_reset_streams_.end()) {
            // a STOP_SENDING without an error closes the stream for sending (see recordPeerStopSending())
            if (pit->second == NGHTTP3_H3_NO_ERROR) {
                return sendOnClosedStream(stream_id, len, end_stream, xsink);
            }
            xsink->raiseException("QUIC-STREAM-RESET",
                "stream %" PRId64 " was reset by peer (error code %" PRIu64 ")",
                stream_id, pit->second);
            return -1;
        }
    }
    // The peer asked us to stop sending (STOP_SENDING) without resetting the stream with an error, as a server
    // does with H3_NO_ERROR after a complete response to a request it did not read to the end (RFC 9114 section
    // 4.1.2): the stream is closed for sending, but the response on it is intact.  A reset with an error is
    // recorded atomically with the STOP_SENDING (both frames are processed in one readPacketLocked() call), so it
    // is reported by the check above.
    {
        auto sit = streams_.find(stream_id);
        if (sit != streams_.end() && sit->second->peer_stop_sending) {
            return sendOnClosedStream(stream_id, len, end_stream, xsink);
        }
    }

    if (it == streaming_body_data_.end()) {
        ASYNC_IO_TRACE("QuicSession::sendStreamData NOT_FOUND session=%lld stream_id=%lld\n",
            (long long)getSessionId(), (long long)stream_id);
        printd(1, "QuicSession::sendStreamData() stream_id=" QLLD " NOT FOUND in streaming_body_data_\n",
            (int64)stream_id);
        // A stream that closed without an error (a reset with an error is reported above), including one the
        // peer closed with STOP_SENDING(H3_NO_ERROR) after its complete response, is closed for sending, so
        // producer loops can distinguish "the stream is closed" from an internal logic error
        if (isClosedStreamLocked(stream_id)) {
            return sendOnClosedStream(stream_id, len, end_stream, xsink);
        }
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "no streaming response for stream %" PRId64, stream_id);
        return -1;
    }

    auto& sbd = it->second;

    // a close frame was staged on the stream (by its WebSocket frame state or by the application): no data frame may
    // follow it (RFC 6455 section 5.5.1), so a data frame (an opcode below the control frames') is refused under the
    // lock the close was staged with; a control frame (a ping) and a FIN without data are not (issue #6077)
    if (!ignore_limit && sbd.close_frame_staged && data && len > 0
            && (static_cast<const uint8_t*>(data)[0] & 0x0f) < WSOP_CLOSE) {
        xsink->raiseException("WEBSOCKET-CLOSING-ERROR", "cannot send data on HTTP/3 stream %" PRId64 ": its "
            "WebSocket connection sent a close frame; no data frame may follow a close frame (RFC 6455 section "
            "5.5.1)", stream_id);
        return -1;
    }

    // Check backpressure: if staging buffer > 1MB, signal caller to retry.
    // sent_bufs holds data already given to nghttp3/ngtcp2 (not counted here
    // because it will be freed via h3AckedStreamDataCallback).
    // Skip backpressure for FIN-only submissions (no data to append) — rejecting
    // the FIN when the buffer is transiently above the threshold would leave the
    // stream open forever if the caller has no retry loop for the FIN.
    // a stream with its own limit (setStreamSendLimit()) refuses data that would take the staged data over it
    if (over_limit) {
        // a closed connection sends nothing more, and the stream's data record, which outlives the close, never
        // drains: a sender told to wait for room (1) would find the wait ended at once (waitForStreamDrain() returns
        // -1) and the record full again, with no end (qore#8432).  The close is reported instead; data within the
        // limit is staged as before, and dropped with the session
        if (closed_.load(std::memory_order_acquire) || isClosed()) {
            return sendOnClosedConnection(stream_id, xsink);
        }
        ASYNC_IO_TRACE("QuicSession::sendStreamData BACKPRESSURE session=%lld stream_id=%lld len=%zu pending=%zu sent_bufs=%zu\n",
            (long long)getSessionId(), (long long)stream_id, len,
            sbd.data.size(), sbd.sent_bufs.size());
        printd(5, "QuicSession::sendStreamData() stream_id=" QLLD " BACKPRESSURE pending=%d\n",
            (int64)stream_id, (int)sbd.data.size());
        if (sbd.send_limit) {
            sbd.refused_len = len;
        }
        sbd.send_refused = true;
        return 1;
    }
    // data taken within the limit ends the wait for room for the refused data; a control frame staged past the limit
    // does not
    if (data && len > 0 && !ignore_limit) {
        sbd.refused_len = 0;
    }

    // Append new data to staging buffer.
    // h3ReadDataCallback moves data into sent_bufs via std::move,
    // leaving data empty for new appends.
    if (data && len > 0) {
        auto bp = static_cast<const uint8_t*>(data);
        sbd.data.insert(sbd.data.end(), bp, bp + len);
    }

    if (end_stream) {
        sbd.eof = true;
        // the server ends its half of a WebSocket tunnel (RFC 9220) when its WebSocket connection has closed, after
        // which the client has nothing left to send: if it has not ended its half, it is asked to stop sending
        // (STOP_SENDING with H3_NO_ERROR, RFC 9114 section 4.1.2), as for a request whose response the server gave
        // before it read the request to its end.  Without this, a client that closes its WebSocket without ending
        // its half (Chromium does) left the stream open for the life of the session, where it counted against the
        // session's limit of bidirectional streams (qore#7786).  STOP_SENDING closes only the client's half: the
        // data staged here is sent all the same.  Other CONNECT tunnels are not stopped: each side of a tunnel ends
        // its half independently
        if (is_server_) {
            auto sit = streams_.find(stream_id);
            // (body_complete: the client has ended its half; fin_received is not set for a server's CONNECT stream)
            if (sit != streams_.end() && sit->second->is_connect && !sit->second->body_complete
                    && sit->second->connect_protocol == "websocket") {
                stopReadingStreamLocked(stream_id);
            }
        }
    }

    // Resume the deferred data reader if it was waiting
    if (sbd.deferred && h3_conn_) {
        printd(5, "QuicSession::sendStreamData() stream_id=" QLLD " resuming deferred stream\n",
            (int64)stream_id);
        int rv = nghttp3_conn_resume_stream(h3_conn_, stream_id);
        if (rv != 0 && rv != NGHTTP3_ERR_STREAM_NOT_FOUND) {
            xsink->raiseException("QUIC-HTTP3-ERROR",
                "nghttp3_conn_resume_stream failed: %s", nghttp3_strerror(rv));
            return -1;
        }
        sbd.deferred = false;
    }

    ASYNC_IO_TRACE("QuicSession::sendStreamData APPEND session=%lld stream_id=%lld len=%zu eof=%d pending=%zu sent_bufs=%zu deferred_cleared=%d\n",
        (long long)getSessionId(), (long long)stream_id, len, end_stream,
        sbd.data.size(), sbd.sent_bufs.size(), (sbd.deferred ? 0 : 1));
    printd(5, "QuicSession::sendStreamData() stream_id=" QLLD " len=%d eof=%d pending=%d deferred=%d\n",
        (int64)stream_id, (int)len, end_stream, (int)sbd.data.size(), sbd.deferred);
    // Direct server-side HTTP/3 stream writes (submitQuicStreamData(), SSE, WebSocket, Connect) are charged against
    // the connection's minimum send rate only while they have data that ngtcp2 has not written to the network yet
    // (isBoundBodyWaiting(); qore#9520); a submission of the end of the stream alone stages no data, so it never waits
    if (is_server_ && pump_bound_set_ && len > 0
            && bound_bodies_.find(stream_id) == bound_bodies_.end()) {
        addBoundBody(stream_id, 0, true);
    }
    pending_write_.store(true, std::memory_order_release);
#ifdef DEBUG
    connect_response_hold_until_ = 0;
#endif
    return 0;
}

int QuicSession::setStreamSendLimit(int64_t stream_id, int64_t limit, ExceptionSink* xsink) {
    if (limit <= 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "invalid send limit %lld for stream %" PRId64 ": must be > 0",
            (long long)limit, stream_id);
        return -1;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streaming_body_data_.find(stream_id);
    if (it == streaming_body_data_.end()) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "cannot set the send limit of stream %" PRId64 ": no streaming "
            "response", stream_id);
        return -1;
    }
    it->second.send_limit = (size_t)limit;
    return 0;
}

int QuicSession::sendStreamControlFrame(int64_t stream_id, const void* data, size_t len, ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    uint8_t opcode = (data && len) ? (static_cast<const uint8_t*>(data)[0] & 0x0f) : 0;
    // a close frame is staged past the limit once per stream: a close is never dropped (issue #5900); one staged
    // before, also by the application (sendStreamCloseFrame()), is not followed by another (issue #6077)
    if (opcode == WSOP_CLOSE) {
        int rv = sendStreamCloseFrame(stream_id, data, len, false, xsink);
        return rv == 2 ? 0 : rv;
    }
    int rv = sendStreamData(stream_id, data, len, false, xsink);
    auto it2 = streaming_body_data_.find(stream_id);
    if (opcode == WSOP_PONG && it2 != streaming_body_data_.end()) {
        // no pong is kept to follow a close frame staged before it
        if (rv == 1 && !it2->second.close_frame_staged) {
            // the staged data is over its limit: the pong is kept, replacing an older one (it answers the most
            // recent ping, RFC 6455 section 5.5.3), and staged by h3ReadDataCallback() once the staged data has
            // been handed to the transport
            const uint8_t* p = static_cast<const uint8_t*>(data);
            it2->second.pending_pong.assign(p, p + len);
            printd(5, "QuicSession::sendStreamControlFrame() stream " QLLD ": staged data over its limit; pong of "
                "%zu bytes kept\n", (int64)stream_id, len);
            return 0;
        }
        if (!rv) {
            // a pong kept before is answered by this newer one
            it2->second.pending_pong.clear();
        }
    }
    return rv;
}

int QuicSession::sendStreamCloseFrame(int64_t stream_id, const void* data, size_t len, bool end_stream,
        ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streaming_body_data_.find(stream_id);
    if (it != streaming_body_data_.end() && it->second.close_frame_staged) {
        // a close frame was staged on the stream before: no other follows it (RFC 6455 section 5.5.1)
        if (end_stream && sendStreamData(stream_id, nullptr, 0, true, xsink) < 0) {
            return -1;
        }
        return 2;
    }
    int rv = sendStreamData(stream_id, data, len, end_stream, xsink, true);
    if (!rv) {
        auto it2 = streaming_body_data_.find(stream_id);
        if (it2 != streaming_body_data_.end()) {
            it2->second.close_frame_staged = true;
            // a pong kept before is not sent after the close frame
            it2->second.pending_pong.clear();
            // the connection's record outlives the stream and the session (#6077).  It is set here, under the
            // session's mutex, because every close frame of the stream is staged here and the callers hold the
            // mutex already (the frame state's close frame comes through sendStreamControlFrame() under it);
            // setting it is one atomic store, which calls nothing, so it cannot block or re-enter
            auto rit = ws_close_records_.find(stream_id);
            if (rit != ws_close_records_.end()) {
                rit->second->setCloseSent();
            }
        }
    }
    return rv;
}

WebSocketCloseRecordRef QuicSession::getWebSocketCloseRecord(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = ws_close_records_.find(stream_id);
    return it == ws_close_records_.end() ? WebSocketCloseRecordRef() : it->second;
}

int QuicSession::waitForStreamDrain(int64_t stream_id, int timeout_ms) {
    (void)timeout_ms;

    {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        auto it = streaming_body_data_.find(stream_id);
        if (it == streaming_body_data_.end() || it->second.locally_cancelled || it->second.engine_cancelled
                || isCancelledServerTunnelLocked(stream_id)) {
            // stream not found or cancelled by this side: it will not drain (qore#9829, qore#9740)
            return -1;
        }
        const QuicStreamingBodyData& sbd = it->second;
        // a stream with its own limit is drained when the data it refused last fits, as sendStreamData() then takes
        // it (issue #6907); otherwise when the staged data is under the backpressure threshold
        if (sbd.send_limit
            ? (sbd.data.empty() || sbd.data.size() + sbd.refused_len <= sbd.send_limit)
            : sbd.data.size() <= QUIC_MAX_STREAM_BODY) {
            return 0;
        }
        // the connection of a WebSocket stream ends: nothing waits for its client to take more data
        auto rit = ws_close_records_.find(stream_id);
        if (rit != ws_close_records_.end() && rit->second->areDrainWaitsEnded()) {
            return -1;
        }
    }

    // a connection that the peer closed, or that is closing, sends nothing more: the stream will not drain
    // (qoretechnologies/qore#7282); isClosed() also covers an idle close and a dropped connection.  The send made
    // again after the wait reports the closed connection (sendOnClosedConnection(), qore#8432)
    return (closed_.load(std::memory_order_acquire) || isClosed()) ? -1 : 1;
}

int64_t QuicSession::streamAckedBytes(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streaming_body_data_.find(stream_id);
    // a connection that the peer closed, or that is closing, takes nothing more, and its streams are gone, as for
    // waitForStreamDrain(): their data records stay until the session is deleted, as the connection's close closes no
    // stream (ngtcp2 calls no stream close callback for it), so a stream whose close the peer's close overtook (its
    // answer to a reset was not sent before the peer closed the connection) still had its record (qore#8066).  A stream
    // that this side cancelled is gone too: its record stays until the client lets the stream close
    if (it == streaming_body_data_.end() || it->second.locally_cancelled
            || closed_.load(std::memory_order_acquire) || isClosed() || isCancelledServerTunnelLocked(stream_id)) {
        return -1;
    }
    int64_t acked = static_cast<int64_t>(it->second.acked_total);
#ifdef DEBUG
    // tests simulate a peer that takes the data of a held stream a little at a time
    acked += qore_dbg_quic_simulated_stream_progress(stream_id);
#endif
    return acked;
}

int64_t QuicSession::streamBufferedBytes(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streaming_body_data_.find(stream_id);
    // as for streamAckedBytes()
    if (it == streaming_body_data_.end() || it->second.locally_cancelled
            || closed_.load(std::memory_order_acquire) || isClosed() || isCancelledServerTunnelLocked(stream_id)) {
        return -1;
    }
    const QuicStreamingBodyData& sbd = it->second;
    size_t rv = sbd.data.size() + sbd.pending_pong.size();
    for (const std::vector<uint8_t>& buf : sbd.sent_bufs) {
        rv += buf.size();
    }
    if (!sbd.sent_bufs.empty()) {
        assert(sbd.front_acked <= sbd.sent_bufs.front().size());
        rv -= sbd.front_acked;
    }
    return static_cast<int64_t>(rv);
}

int QuicSession::streamSendFlushed(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streaming_body_data_.find(stream_id);
    if (it == streaming_body_data_.end() || it->second.locally_cancelled
            || closed_.load(std::memory_order_acquire) || isClosed()) {
        return 0;
    }
    // the data handed to nghttp3 stays in sent_bufs until the peer acknowledges it: data moved there can still be
    // unsent when flow control blocks the stream
    return (it->second.data.empty() && it->second.pending_pong.empty() && it->second.sent_bufs.empty()) ? 0 : 1;
}

void QuicSession::notifyStreamDrain() {
    wakeStreamDrainWaiters();
#ifdef DEBUG
    // dbg_quic_wait_session(): called on every path that closes the connection (qore#9740)
    qore_dbg_quic_notify_idle_waiters();
#endif
}

void QuicSession::registerStreamDrainWaiter(const std::string& sock_hash) {
    quicRegisterSocketWaiter(drain_waiters_mtx_, drain_waiters_, sock_hash);
}

void QuicSession::unregisterStreamDrainWaiter(const std::string& sock_hash) {
    quicUnregisterSocketWaiter(drain_waiters_mtx_, drain_waiters_, sock_hash);
}

void QuicSession::wakeStreamDrainWaiters() {
    quicWakeSocketWaiters(drain_waiters_mtx_, drain_waiters_);
}

void QuicSession::notifyStreamData() {
    if (has_stream_data_waiters_.load(std::memory_order_seq_cst)) {
        wakeStreamDataWaiters();
    }
}

void QuicSession::registerStreamDataWaiter(const std::string& sock_hash) {
    quicRegisterSocketWaiter(stream_data_waiters_mtx_, stream_data_waiters_, sock_hash, &has_stream_data_waiters_);
}

void QuicSession::unregisterStreamDataWaiter(const std::string& sock_hash) {
    quicUnregisterSocketWaiter(stream_data_waiters_mtx_, stream_data_waiters_, sock_hash, &has_stream_data_waiters_);
}

void QuicSession::wakeStreamDataWaiters() {
    quicWakeSocketWaiters(stream_data_waiters_mtx_, stream_data_waiters_);
}

void QuicSession::shutdownStreamReads() {
    {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        // the first end of a body counts: one that the client or the connection has ended before is not marked, so that
        // getStreamBodyIncompleteReason() gives that end (qore#9817)
        const bool closed = is_server_ && (isMarkedClosed() || isClosed());
        for (auto& [id, info] : streams_) {
            (void)id;
            if (closed || (is_server_ && info->peer_reset_received)) {
                continue;
            }
            info->stream_data_shutdown = true;
            info->stream_data_aborted = true;
        }
    }
    // Wake every controller-backed readQuicStreamDataBlock() poll op so it
    // re-runs continuePoll → takeStreamData and observes the shutdown flag.
    notifyStreamData();
}

void QuicSession::shutdownStreamRead(int64_t stream_id) {
    {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        auto it = streams_.find(stream_id);
        if (it == streams_.end()) {
            // Stream already gone — nothing to abort; the readQuicStreamDataBlock
            // caller (if any) is either already unwinding or never blocked.
            return;
        }
        it->second->stream_data_shutdown = true;
    }
    // Wake every controller-backed readQuicStreamDataBlock() poll op for this
    // session — coarser than strictly necessary (we'd only need to wake the
    // poll-op for this stream id) but the notify is cheap and the poll-ops
    // re-check their own stream state, so a spurious wake-up is harmless.
    notifyStreamData();
}

void QuicSession::notifyDatagramData() {
    wakeDatagramWaiters();
}

void QuicSession::registerDatagramWaiter(const std::string& sock_hash) {
    quicRegisterSocketWaiter(datagram_waiters_mtx_, datagram_waiters_, sock_hash);
}

void QuicSession::unregisterDatagramWaiter(const std::string& sock_hash) {
    quicUnregisterSocketWaiter(datagram_waiters_mtx_, datagram_waiters_, sock_hash);
}

void QuicSession::wakeDatagramWaiters() {
    quicWakeSocketWaiters(datagram_waiters_mtx_, datagram_waiters_);
}

// ===== Extended CONNECT (RFC 9220) =====

int QuicSession::submitConnectResponse(int64_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink) {
    if (h3_check_final_status(status_code, "QUIC-HTTP3-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    // Build header name-value pairs OUTSIDE the lock
    std::vector<nghttp3_nv> nva;
    nva.reserve(headers.size() + 1);
    auto add_nv = [&nva](const char* name, size_t namelen,
                          const char* value, size_t valuelen) {
        nva.push_back({
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(name)),
            const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(value)),
            namelen, valuelen, NGHTTP3_NV_FLAG_NONE
        });
    };

    // Status pseudo-header
    std::string status_str = std::to_string(status_code);
    add_nv(":status", 7, status_str.c_str(), status_str.size());

    // Regular headers (HTTP/3 requires lowercase, no hop-by-hop)
    std::vector<std::string> lower_keys;
    lower_keys.reserve(headers.size());
    for (const auto& h : headers) {
        if (h.first.empty() || h.first[0] == ':') {
            continue;
        }
        std::string lower_key = h.first;
        std::transform(lower_key.begin(), lower_key.end(), lower_key.begin(),
                       [](unsigned char c) { return qore_ascii_tolower(c); });
        if (isForbiddenResponseHeader(lower_key)) {
            continue;
        }
        lower_keys.push_back(std::move(lower_key));
        add_nv(lower_keys.back().c_str(), lower_keys.back().size(),
                h.second.c_str(), h.second.size());
    }

    // Always set up data reader — CONNECT response uses deferred streaming
    // with no_end_stream semantics (stream stays open for bidirectional tunnel)
    nghttp3_data_reader dr;
    dr.read_data = h3ReadDataCallback;

    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }

    // Validate: stream must exist and be a CONNECT request
    auto sit = streams_.find(stream_id);
    if (sit == streams_.end()) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "stream %" PRId64 " not found", stream_id);
        return -1;
    }
    if (!sit->second->is_connect) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "stream %" PRId64 " is not a CONNECT request", stream_id);
        return -1;
    }

    // Guard against double submit
    if (responseSubmittedLocked(stream_id)) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "response already submitted for stream %" PRId64, stream_id);
        return -1;
    }

    // a 2xx response other than 204 opens the tunnel, and the client drops its content-length; any other response is
    // checked as every response, so that it is never malformed (qoretechnologies/qore#7212; see
    // QoreHttpResponseBodyRule)
    const bool tunnel = status_code >= 200 && status_code < 300 && status_code != 204;
    QoreHttpResponseBodyRule rule(status_code, "CONNECT");
    if (!tunnel) {
        for (const auto& h : headers) {
            rule.add(h.first.data(), h.first.size(), h.second.data(), h.second.size());
        }
        std::string rule_err = rule.check(-1);
        if (!rule_err.empty()) {
            xsink->raiseException("QUIC-HTTP3-ERROR", "%s", rule_err.c_str());
            return -1;
        }
    }

    // Create deferred streaming body data entry — the CONNECT tunnel keeps the
    // stream open indefinitely; h3ReadDataCallback returns NGHTTP3_ERR_WOULDBLOCK
    // until data is pushed via sendStreamData()
    auto& sbd = streaming_body_data_[stream_id];
    sbd = QuicStreamingBodyData{};
    sbd.deferred = true;
    sbd.no_end_stream = true;  // CONNECT tunnel: keep stream open for bidirectional data
    if (!tunnel) {
        sbd.no_body = rule.noBody();
        sbd.content_length = rule.streamLength();
    }

    int rv = quic_submit_response(h3_conn_, stream_id, nva.data(), nva.size(), &dr);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR",
            "nghttp3_conn_submit_response failed for CONNECT stream: %s",
            nghttp3_strerror(rv));
        streaming_body_data_.erase(stream_id);
        return -1;
    }
    responded_streams_.insert(stream_id);

    pending_write_.store(true, std::memory_order_release);
#ifdef DEBUG
    if (QoreEnvironmentValue hold_ms_holder("QORE_QUIC_DEFER_CONNECT_RESPONSE_MS");
            const char* hold_ms = hold_ms_holder.c_str()) {
        connect_response_hold_until_ = timestamp()
            + static_cast<ngtcp2_tstamp>(atoi(hold_ms)) * 1000 * 1000;
    }
#endif
    updateKeepAliveAfterStreamStateChangeLocked();
    return 0;
}

void QuicSession::appendConnectStreamDataLocked(int64_t stream_id, const uint8_t* data, size_t len) {
    auto& buf = connect_stream_data_[stream_id];
    buf.insert(buf.end(), data, data + len);
#ifdef DEBUG
    qore_dbg_quic_connect_buffered.fetch_add(static_cast<int64_t>(len), std::memory_order_relaxed);
#endif
}

std::vector<uint8_t> QuicSession::takeConnectStreamDataLocked(int64_t stream_id) {
    std::vector<uint8_t> rv;
    auto it = connect_stream_data_.find(stream_id);
    if (it != connect_stream_data_.end()) {
        rv.swap(it->second);
#ifdef DEBUG
        qore_dbg_quic_connect_buffered.fetch_sub(static_cast<int64_t>(rv.size()), std::memory_order_relaxed);
#endif
    }
    return rv;
}

void QuicSession::eraseConnectStreamDataLocked(int64_t stream_id) {
    auto it = connect_stream_data_.find(stream_id);
    if (it != connect_stream_data_.end()) {
#ifdef DEBUG
        qore_dbg_quic_connect_buffered.fetch_sub(static_cast<int64_t>(it->second.size()), std::memory_order_relaxed);
#endif
        connect_stream_data_.erase(it);
    }
}

QoreValue QuicSession::readConnectStreamData(int64_t stream_id, ExceptionSink* xsink, bool* credit_due) {
    if (credit_due) {
        *credit_due = false;
    }
    if (!is_server_) {
        // a client holds the data of a CONNECT stream once, in its body (issue #5821)
        std::vector<char> data;
        {
            std::lock_guard<QuicSessionMutex> lock(mtx_);
            auto it = streams_.find(stream_id);
            // only a CONNECT stream's data is read here; the response body of any other stream is its response's
            if (it == streams_.end() || !it->second->is_connect || it->second->body.empty()) {
                return QoreValue();  // NOTHING
            }
            data.swap(it->second->body);
            // the data is consumed now
            if (it->second->credit_on_consume && creditConsumedStreamData(stream_id, data.size()) && credit_due) {
                *credit_due = true;
            }
        }
        // the value is made without the session lock, which the I/O thread takes for every packet
        SimpleRefHolder<BinaryNode> bin(new BinaryNode());
        bin->append(data.data(), data.size());
        return bin.release();
    }
    std::vector<uint8_t> data;
    {
        // mtx_ first, then connect_data_mutex_, as for a registration: the stream credit of the data buffered without
        // a registration was deferred when it arrived (h3RecvDataCallback()), and is granted now that it is consumed
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::lock_guard<std::mutex> lg(connect_data_mutex_);
        // Extract data with swap — avoids copy and releases vector memory
        data = takeConnectStreamDataLocked(stream_id);
        if (data.empty()) {
            return QoreValue();  // NOTHING
        }
        size_t credit = takeDeferredStreamCreditLocked(stream_id, data.size());
        if (credit && conn_) {
            grantConnectQueueCreditLocked(stream_id, credit);
            if (credit_due) {
                *credit_due = true;
            }
        }
    }
    // the value is made without the session's locks
    SimpleRefHolder<BinaryNode> bin(new BinaryNode());
    bin->append(data.data(), data.size());
    return bin.release();
}

void QuicSession::registerConnectStreamQueue(int64_t stream_id, Queue* queue, const std::string& wake_hash) {
    // the stream credit that a frame state's hook grants when its stream ends wakes the I/O thread after the
    // session's locks are released (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral;
    std::string wake = registerConnectStreamQueueIntern(stream_id, queue, wake_hash);
    // the I/O thread sends the stream credit granted; woken without the session's locks (issue #5877)
    if (!wake.empty()) {
        qore_http_stream_wake_socket(wake);
    }
}

std::string QuicSession::registerConnectStreamQueueIntern(int64_t stream_id, Queue* queue,
        const std::string& wake_hash) {
    ExceptionSink xsink;
    // the reference is the registration's once it is stored
    ReferenceHolder<Queue> queue_holder(queue, &xsink);
    // released after the locks
    EndedQuicConsumer replaced(mtx_);
    EndedQuicConsumer ended(mtx_);

    // mtx_ first, then connect_data_mutex_ (the lock order of cleanupStream() and the callbacks): the data that a new
    // registration takes from an earlier one can be pushed here, whose stream credit is granted
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    bool already_complete = false;
    {
        auto sit = streams_.find(stream_id);
        if ((sit != streams_.end() && sit->second->body_complete) || isServerStreamEndedLocked(stream_id)) {
            already_complete = true;
        }
    }

    std::lock_guard<std::mutex> lg(connect_data_mutex_);
#ifdef DEBUG
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicConnectQueueLock);
#endif
    if (connect_queue_wake_hash_.empty()) {
        connect_queue_wake_hash_ = wake_hash;
    }

    // a registration that replaces another takes the data that the other one's queue had no room for, which goes to
    // the new queue first (issue #5877)
    std::deque<ConnectQueueData> earlier;
    auto existing = connect_stream_queues_.find(stream_id);
    if (existing != connect_stream_queues_.end()) {
        takeConnectQueuePendingLocked(existing->second, earlier);
        finishConnectQueueLocked(existing->second, replaced);
        connect_stream_queues_.erase(existing);
    }
    ConnectStreamQueue& e = connect_stream_queues_[stream_id];
    e.queue = queue_holder.release();

    // the data counts for the creator of the queue, also if it arrived before (qore#10483)
    QoreSandboxReceivedData received;
    // the data taken from an earlier registration is pushed first, then the data buffered before the registration,
    // whose stream credit a server defers when it arrives (h3RecvDataCallback()): it is withheld from here on like that
    // of data the queue has no room for, and granted when the queue takes it
    uint64_t credit = 0;
    while (!earlier.empty()) {
        ConnectQueueData& d = earlier.front();
        size_t len = d.data->size();
        bool withheld = d.withheld;
        BinaryNode* data = d.data.release();
        earlier.pop_front();
        if (pushConnectQueueLocked(e, data, withheld) != ConnectQueuePush::Pending && withheld) {
            credit += len;
        }
    }
    {
        std::vector<uint8_t> buffered = takeConnectStreamDataLocked(stream_id);
        if (!buffered.empty()) {
            SimpleRefHolder<BinaryNode> bin(new BinaryNode());
            bin->append(buffered.data(), buffered.size());
            printd(5, "QuicSession::registerConnectStreamQueue() stream_id=" QLLD
                " flushing %d buffered bytes to Queue\n", (int64)stream_id, (int)buffered.size());
            size_t deferred = takeDeferredStreamCreditLocked(stream_id, buffered.size());
            // the credit of all of the data was deferred; only a stream that has closed has none left, as it was
            // settled then (streamCloseCallback()), while the data stays until the stream is released
            assert(deferred == buffered.size() || !is_server_ || (!deferred && isClosedStreamLocked(stream_id)));
            if (pushConnectQueueLocked(e, bin.release(), deferred != 0) != ConnectQueuePush::Pending) {
                credit += deferred;
            }
        }
    }
    eraseConnectStreamDataLocked(stream_id);
    std::string wake;
    if (credit && conn_) {
        grantConnectQueueCreditLocked(stream_id, credit);
        wake = connect_queue_wake_hash_;
    }

    // If END_STREAM already arrived before registration, push the end after the data and release the registration
    if (already_complete) {
        printd(5, "QuicSession::registerConnectStreamQueue() stream_id=" QLLD
            " END_STREAM already received, pushing sentinel\n", (int64)stream_id);
        endConnectQueueLocked(e, ended);
        connect_stream_queues_.erase(stream_id);
    }
    return wake;
}

//! Records the bytes whose stream credit is withheld for bounded CONNECT stream Queues, for the tests (issue #5877)
static void qore_quic_connect_queue_pending([[maybe_unused]] int64_t delta) {
#ifdef DEBUG
    qore_dbg_quic_connect_queue_pending_add(delta);
#endif
}

QuicSession::ConnectQueuePush QuicSession::pushConnectQueueLocked(ConnectStreamQueue& e, BinaryNode* data,
        bool withheld) {
    SimpleRefHolder<BinaryNode> holder(data);
    if (e.discarding) {
        return ConnectQueuePush::Discarded;
    }
    // the data keeps its order behind the data that waits for room
    if (e.pending.empty()) {
        // the queue's exceptions are not raised: a queue that refuses data discards it
        ExceptionSink push_xsink;
        QoreQueue::TryPushResult rc = qore_queue_ops(e.queue).tryPush(&push_xsink, *holder);
        push_xsink.clear();
        if (rc != QoreQueue::QTP_FULL) {
            // the queue took the reference
            holder.release();
            if (rc == QoreQueue::QTP_PUSHED) {
                return ConnectQueuePush::Pushed;
            }
            // deleted or in an error state: the queue takes no more data
            e.discarding = true;
            return ConnectQueuePush::Discarded;
        }
        if (!e.room) {
            // the listener is the registration's once the queue has it
            std::shared_ptr<QoreQueueRoomListener> room
                = std::make_shared<HttpStreamQueueRoomListener>(connect_queue_wake_hash_);
            qore_queue_ops(e.queue).addRoomListener(room);
            e.room = std::move(room);
            // room may have appeared before the listener was added
            ExceptionSink retry_xsink;
            rc = qore_queue_ops(e.queue).tryPush(&retry_xsink, *holder);
            retry_xsink.clear();
            if (rc != QoreQueue::QTP_FULL) {
                holder.release();
                if (rc == QoreQueue::QTP_PUSHED) {
                    return ConnectQueuePush::Pushed;
                }
                e.discarding = true;
                return ConnectQueuePush::Discarded;
            }
        }
    }
    size_t len = holder->size();
    e.pending.emplace_back(nullptr, withheld);
    e.pending.back().data = holder.release();
    if (withheld) {
        qore_quic_connect_queue_pending(static_cast<int64_t>(len));
    }
    connect_queue_pending_.store(true, std::memory_order_release);
    return ConnectQueuePush::Pending;
}

uint64_t QuicSession::releaseConnectQueuePendingLocked(ConnectStreamQueue& e) {
    uint64_t withheld_bytes = 0;
    for (ConnectQueueData& d : e.pending) {
        if (d.data && d.withheld) {
            withheld_bytes += d.data->size();
            qore_quic_connect_queue_pending(-static_cast<int64_t>(d.data->size()));
        }
    }
    // the holders release the data
    e.pending.clear();
    return withheld_bytes;
}

uint64_t QuicSession::takeConnectQueuePendingLocked(ConnectStreamQueue& e, std::deque<ConnectQueueData>& out) {
    if (e.discarding) {
        return 0;
    }
    uint64_t withheld_bytes = 0;
    while (!e.pending.empty()) {
        ConnectQueueData& d = e.pending.front();
        out.emplace_back(nullptr, d.withheld);
        out.back().data = d.data.release();
        if (d.withheld) {
            size_t len = out.back().data->size();
            withheld_bytes += len;
            qore_quic_connect_queue_pending(-static_cast<int64_t>(len));
        }
        e.pending.pop_front();
    }
    return withheld_bytes;
}

size_t QuicSession::takeDeferredStreamCreditLocked(int64_t stream_id, size_t len) {
    auto i = deferred_stream_credit_.find(stream_id);
    if (i == deferred_stream_credit_.end()) {
        return 0;
    }
    size_t take = std::min(len, i->second);
    if (!(i->second -= take)) {
        deferred_stream_credit_.erase(i);
    }
#ifdef DEBUG
    // the credit leaves the deferred accounting; a queue that has no room for the data withholds it from here on
    qore_dbg_stream_credit_credited(take);
#endif
    return take;
}

void QuicSession::grantConnectQueueCreditLocked(int64_t stream_id, uint64_t credit) {
    if (credit && conn_) {
        ngtcp2_conn_extend_max_stream_offset(conn_, stream_id, credit);
    }
}

uint64_t QuicSession::finishConnectQueueLocked(ConnectStreamQueue& e, EndedQuicConsumer& ended) {
    if (e.room && e.queue) {
        qore_queue_ops(e.queue).removeRoomListener(e.room.get());
    }
    e.room.reset();
    uint64_t withheld = releaseConnectQueuePendingLocked(e);
    if (e.queue) {
        assert(!ended.queue);
        ended.queue = e.queue;
        e.queue = nullptr;
    }
    return withheld;
}

void QuicSession::endConnectQueueLocked(ConnectStreamQueue& e, EndedQuicConsumer& ended) {
    if (!e.discarding && e.queue) {
        // no more of the stream's data can arrive: the data that waits is pushed without a limit, then the end
        while (!e.pending.empty()) {
            ConnectQueueData& d = e.pending.front();
            if (d.withheld) {
                qore_quic_connect_queue_pending(-static_cast<int64_t>(d.data->size()));
            }
            // the queue takes the reference whatever the result
            BinaryNode* data = d.data.release();
            e.pending.pop_front();
            ExceptionSink push_xsink;
            QoreQueue::TryPushResult rc = qore_queue_ops(e.queue).tryPush(&push_xsink, data, true);
            push_xsink.clear();
            if (rc != QoreQueue::QTP_PUSHED) {
                e.discarding = true;
                break;
            }
        }
        if (!e.discarding) {
            ExceptionSink push_xsink;
            qore_queue_ops(e.queue).tryPush(&push_xsink, QoreValue(), true);
            push_xsink.clear();
        }
    }
    // releases the data that a queue that takes no more data was not given
    finishConnectQueueLocked(e, ended);
}

bool QuicSession::drainConnectStreamQueues() {
    if (!connect_queue_pending_.load(std::memory_order_acquire)) {
        return false;
    }
    // the lock order of the callbacks: mtx_ (the connection), then connect_data_mutex_
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    std::lock_guard<std::mutex> lg(connect_data_mutex_);
    connect_queue_pending_.store(false, std::memory_order_release);
    bool credited = false;
    for (auto& [stream_id, e] : connect_stream_queues_) {
        uint64_t credit = 0;
        while (!e.pending.empty() && !e.discarding) {
            ConnectQueueData& d = e.pending.front();
            size_t len = d.data->size();
            ExceptionSink push_xsink;
            QoreQueue::TryPushResult rc = qore_queue_ops(e.queue).tryPush(&push_xsink, *d.data);
            push_xsink.clear();
            if (rc == QoreQueue::QTP_FULL) {
                if (!e.room) {
                    std::shared_ptr<QoreQueueRoomListener> room
                        = std::make_shared<HttpStreamQueueRoomListener>(connect_queue_wake_hash_);
                    qore_queue_ops(e.queue).addRoomListener(room);
                    e.room = std::move(room);
                    // room may have appeared before the listener was added
                    continue;
                }
                break;
            }
            // pushed, or taken by a queue that takes no more data: the queue took the reference
            d.data.release();
            bool withheld = d.withheld;
            e.pending.pop_front();
            if (rc != QoreQueue::QTP_PUSHED) {
                e.discarding = true;
            }
            if (withheld) {
                qore_quic_connect_queue_pending(-static_cast<int64_t>(len));
                credit += len;
            }
        }
        if (e.discarding) {
            credit += releaseConnectQueuePendingLocked(e);
        }
        if (!e.pending.empty()) {
            connect_queue_pending_.store(true, std::memory_order_release);
        }
        if (credit && conn_) {
            grantConnectQueueCreditLocked(stream_id, credit);
            credited = true;
        }
    }
    return credited;
}

void QuicSession::deregisterConnectStreamQueue(int64_t stream_id) {
    // released after the locks
    EndedQuicConsumer ended(mtx_);
    std::string wake_hash;
    {
        // mtx_ first, then connect_data_mutex_: the stream credit of the data that the queue had no room for is granted
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::lock_guard<std::mutex> lg(connect_data_mutex_);
        auto it = connect_stream_queues_.find(stream_id);
        if (it == connect_stream_queues_.end()) {
            return;
        }
        // the data that the queue had no room for stays the stream's: it is buffered in its order for a later
        // registration, as the data that arrives without a registration is (issue #5877).  On a server, its credit is
        // deferred like that of such data and granted when a registration takes it (h3RecvDataCallback()); a client
        // buffers data with its credit granted
        std::deque<ConnectQueueData> held;
        uint64_t credit = takeConnectQueuePendingLocked(it->second, held);
        finishConnectQueueLocked(it->second, ended);
        connect_stream_queues_.erase(it);
        for (ConnectQueueData& d : held) {
            appendConnectStreamDataLocked(stream_id, static_cast<const uint8_t*>(d.data->getPtr()), d.data->size());
        }
        if (!credit) {
            return;
        }
        if (is_server_) {
            // a stream that has closed takes no more credit, and what was deferred for it has been settled
            // (streamCloseCallback())
            if (!isClosedStreamLocked(stream_id)) {
                deferred_stream_credit_[stream_id] += credit;
#ifdef DEBUG
                qore_dbg_stream_credit_deferred(credit);
#endif
            }
            return;
        }
        if (!conn_) {
            return;
        }
        grantConnectQueueCreditLocked(stream_id, credit);
        wake_hash = connect_queue_wake_hash_;
    }
    // the I/O thread sends the credit; woken without the session's locks
    if (!wake_hash.empty()) {
        qore_http_stream_wake_socket(wake_hash);
    }
}

void QuicSession::registerConnectStreamFrameState(int64_t stream_id, Queue* msg_queue,
        const std::string& wake_hash_arg) {
    std::string wake_hash;
    {
        // the credit that the data fed at the registration has granted wakes the I/O thread after the session's locks
        // are released (when this deferral ends)
        HttpStreamWakeDeferral deferral;
        wake_hash = registerConnectStreamFrameStateIntern(stream_id, msg_queue, wake_hash_arg);
    }
    // the I/O thread sends the stream credit granted; woken without the session's locks (issue #5877)
    if (!wake_hash.empty()) {
        qore_http_stream_wake_socket(wake_hash);
    }
}

std::string QuicSession::registerConnectStreamFrameStateIntern(int64_t stream_id, Queue* msg_queue,
        const std::string& wake_hash_arg) {
    ExceptionSink xsink;
    std::string wake_hash;
    // mtx_ first, then connect_data_mutex_: the stream credit of the data that a raw Queue registration had no room
    // for is granted here (issue #5877).  What the registration replaces is released after the locks
    EndedQuicConsumer replaced(mtx_);
    // the reference of this call: the last one if the registration ends at once, as the stream has ended
    EndedQuicConsumer registered(mtx_);
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    // the record of the stream's close frame exists before the stream can carry one, so that the connection's stream
    // context gets it also if it is created after the frame state's close frame and the end of the stream (#6077)
    WebSocketCloseRecord::PeerEndedFlag peer_ended;
    {
        auto rit = ws_close_records_.find(stream_id);
        if (rit == ws_close_records_.end()) {
            WebSocketCloseRecordRef rec = WebSocketCloseRecordRef::create();
            auto it = streaming_body_data_.find(stream_id);
            if (it != streaming_body_data_.end() && it->second.close_frame_staged) {
                rec->setCloseSent();
            }
            rit = ws_close_records_.emplace(stream_id, std::move(rec)).first;
        }
        peer_ended = rit->second->getPeerEndedFlag();
    }

    // Capture a weak self-reference via 'this' — safe because the QuicSession
    // outlives the frame state (the frame state is stored inside the session
    // itself and gets released when the session is destroyed or the stream
    // is cleaned up).  The send callback runs on the I/O thread while we
    // already hold mtx_ (recursive), so calling sendStreamData is safe.
    WebSocketStreamFrameState::SendCallback send_cb =
        [this, stream_id](BinaryNode* frame_bytes) {
            ExceptionSink cxsink;
            if (!frame_bytes) {
                return;
            }
            SimpleRefHolder<BinaryNode> holder(frame_bytes);
            // a pong or a close echo is never refused for a full buffer (issue #5900)
            int rv = sendStreamControlFrame(stream_id, holder->getPtr(), holder->size(), &cxsink);
            if (cxsink || rv < 0) {
                // Send failures here are non-fatal for incoming data
                // processing — the transport teardown path will handle
                // the close.  Log via printd at high verbosity.
                printd(5, "QuicSession frame_state send_cb: sendStreamData "
                    "rv=%d xsink=%d\n", rv, (int)(cxsink ? 1 : 0));
                cxsink.clear();
            }
        };

    std::shared_ptr<WebSocketStreamFrameState>& frame_state = registered.frame_state;
    frame_state = std::make_shared<WebSocketStreamFrameState>(
        msg_queue, std::move(send_cb), /* is_server */ is_server_);
    // a server takes the stream's data only as fast as the handler takes its messages: the stream credit is granted
    // when a message is taken (and in advance for a message in progress, within the connection's budget); installed
    // before any data is fed
    if (is_server_) {
        // one of a parent process grants nothing in this one, so the streams of this process have a budget of their own
        if (!ws_advance_budget_ || ws_advance_budget_->isInherited()) {
            ws_advance_budget_ = std::make_shared<HttpStreamAdvanceBudget>(WS_DEFAULT_MAX_FRAME_SIZE);
        }
        frame_state->setConsumeHook(std::make_shared<HttpStreamConsumeHook<QuicSession, int64_t>>(weak_from_this(),
            stream_id, wake_hash_arg, ws_advance_budget_));
        // the messages that wait for the handler are bounded too: their number, by the stream's window
        frame_state->setMessageBound(
            QUIC_SERVER_INITIAL_MAX_STREAM_DATA / WebSocketStreamFrameState::WaitingMessageCost,
            std::make_shared<HttpStreamQueueRoomListener>(wake_hash_arg, ws_resume_));
    }
    // once the client has ended the connection, a send that waits for room in the stream's buffer ends
    // (waitForStreamDrain()); called with connect_data_mutex_ held for the end of the stream, so it takes no lock of
    // the session but that of the drain waiters
    frame_state->setPeerEndCallback([this, peer_ended]() {
        peer_ended->store(true, std::memory_order_release);
        notifyStreamDrain();
    });

    // Stage the registration under connect_data_mutex_; flush any buffered
    // data through the new state machine immediately so we don't lose
    // bytes that arrived before registration completed.
    std::lock_guard<std::mutex> lg(connect_data_mutex_);
    if (connect_queue_wake_hash_.empty()) {
        connect_queue_wake_hash_ = wake_hash_arg;
    }

    auto existing = connect_stream_frame_states_.find(stream_id);
    if (existing != connect_stream_frame_states_.end()) {
        // Defensive: a previous registration; replace it
        replaced.frame_state = std::move(existing->second);
        connect_stream_frame_states_.erase(existing);
    }

    // If a raw Queue was registered for the same stream, drop it — the
    // frame state takes over.  Its ref was owned by us.  The data that the queue had no room for goes to the frame
    // state first (issue #5877)
    std::deque<ConnectQueueData> held;
    uint64_t credit = 0;
    auto q_existing = connect_stream_queues_.find(stream_id);
    if (q_existing != connect_stream_queues_.end()) {
        credit = takeConnectQueuePendingLocked(q_existing->second, held);
        finishConnectQueueLocked(q_existing->second, replaced);
        connect_stream_queues_.erase(q_existing);
    }

    connect_stream_frame_states_[stream_id] = frame_state;

    // on a server, the credit withheld for the data that the queue had no room for is granted by the hook as the
    // messages made from it are taken, as for the data buffered before the registration (see h3RecvDataCallback())
    if (credit && is_server_) {
        deferred_stream_credit_[stream_id] += credit;
#ifdef DEBUG
        qore_dbg_stream_credit_deferred(credit);
#endif
        credit = 0;
    }
    for (ConnectQueueData& d : held) {
        frame_state->feedData(d.data->getPtr(), d.data->size());
    }
    if (credit && conn_) {
        grantConnectQueueCreditLocked(stream_id, credit);
        wake_hash = connect_queue_wake_hash_;
    }

    // Flush any buffered bytes from connect_stream_data_ into the state machine
    {
        std::vector<uint8_t> buffered = takeConnectStreamDataLocked(stream_id);
        if (!buffered.empty()) {
            frame_state->feedData(buffered.data(), buffered.size());
        }
    }
    eraseConnectStreamDataLocked(stream_id);

    // no more data arrives, as the client has ended its side already or the stream has ended (the same test as in
    // registerConnectStreamQueueIntern()): the consumer gets the end after the data, and the registration is released.
    // If the client ended the stream with its FIN while decoding waits for the handler, the registration stays until
    // the frames that wait are decoded and the end follows them (resumeConnectStreamFrameStates())
    auto sit = streams_.find(stream_id);
    const bool server_ended = isServerStreamEndedLocked(stream_id);
    if ((sit != streams_.end() && sit->second->body_complete) || server_ended) {
        if (frame_state->pushCloseSentinel(!server_ended)) {
            connect_stream_frame_states_.erase(stream_id);
        }
    }

    // Ownership: the caller transferred ONE reference of msg_queue to us;
    // that reference now lives inside `frame_state` (which derefs it in
    // its destructor).  No deref here — doing so would release the queue
    // out from under the state machine.
    xsink.clear();
    return wake_hash;
}

void QuicSession::resumeConnectStreamFrameStates() {
    // the flag is cleared before the states are read: a message taken meanwhile sets it again
    if (!ws_resume_->exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    // mtx_ first, as for the data of a packet (h3RecvDataCallback()); the frame states are fed without
    // connect_data_mutex_, as their send callback takes mtx_ and the lock order is mtx_, then connect_data_mutex_
    // released after the lock: a frame state deregistered meanwhile ends here, and its hook's credit takes mtx_
    std::vector<std::shared_ptr<WebSocketStreamFrameState>> paused;
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    {
        std::lock_guard<std::mutex> lg(connect_data_mutex_);
        for (auto& i : connect_stream_frame_states_) {
            if (i.second->isPaused()) {
                paused.push_back(i.second);
            }
        }
    }
    for (auto& fs : paused) {
        fs->resume();
    }
    // a frame state whose stream the client ended while it waited has pushed the end after its last frame: its
    // registration is released (after the lock, by the vector)
    std::lock_guard<std::mutex> lg(connect_data_mutex_);
    for (auto& fs : paused) {
        if (!fs->isEnded()) {
            continue;
        }
        for (auto i = connect_stream_frame_states_.begin(), e = connect_stream_frame_states_.end(); i != e; ++i) {
            if (i->second == fs) {
                connect_stream_frame_states_.erase(i);
                break;
            }
        }
    }
}

void QuicSession::setStreamWebSocketMessageLimit(int64_t stream_id, size_t size) {
    // mtx_ first, then connect_data_mutex_: the budget is made under mtx_
    std::lock_guard<QuicSessionMutex> session_lock(mtx_);
    std::lock_guard<std::mutex> lock(connect_data_mutex_);
    // the connection's budget is twice the largest message limit of its streams
    if (ws_advance_budget_) {
        ws_advance_budget_->noteLimit(size ? size : WS_DEFAULT_MAX_FRAME_SIZE);
    }
    auto it = connect_stream_frame_states_.find(stream_id);
    if (it != connect_stream_frame_states_.end()) {
        it->second->setMaxMessageSize(size);
    }
}

int64_t QuicSession::getStreamWebSocketLastDataUs(int64_t stream_id) const {
    std::lock_guard<std::mutex> lock(connect_data_mutex_);
    auto it = connect_stream_frame_states_.find(stream_id);
    return it == connect_stream_frame_states_.end() ? -1 : it->second->getLastDataUs();
}

void QuicSession::deregisterConnectStreamFrameState(int64_t stream_id) {
    // the stream credit that a frame state's hook grants when its stream ends wakes the I/O thread after the
    // session's locks are released (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral;
    // released after the lock
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<std::mutex> lg(connect_data_mutex_);
    auto it = connect_stream_frame_states_.find(stream_id);
    if (it != connect_stream_frame_states_.end()) {
        ended.frame_state = std::move(it->second);
        connect_stream_frame_states_.erase(it);
    }
}

int QuicSession::getValuesForCheck(QoreListNode& values) const {
    // the values of a queue are given as a list, which the walk reads as any list
    auto add = [&values](Queue* queue) {
        QoreListNode* l = queue ? qore_queue_check_values(queue) : nullptr;
        if (l) {
            values.push(l, nullptr);
        }
        return queue && !l ? -1 : 0;
    };
    {
        // the data that a queue had no room for is binary data
        QoreMutexValueLock l(connect_data_mutex_);
        if (!l) {
            return -1;
        }
        for (const auto& [stream_id, e] : connect_stream_queues_) {
            if (add(e.queue)) {
                return -1;
            }
        }
        for (const auto& [stream_id, frame_state] : connect_stream_frame_states_) {
            if (add(frame_state->getMsgQueue())) {
                return -1;
            }
        }
    }
    QoreMutexValueLock l(datagram_mutex_);
    if (!l) {
        return -1;
    }
    for (const auto& [stream_id, r] : datagram_qqueues_) {
        if (add(r.queue)) {
            return -1;
        }
    }
    return 0;
}

// ===== Stream Management =====
// THREADING INVARIANT: getOrCreateStream() and markStreamComplete() must only be
// called while holding mtx_. All current call paths satisfy this:
//   - submitRequest()/submitResponse()/setupHttp3(): explicit lock_guard<recursive_mutex>
//   - nghttp3 callbacks (h3BeginHeaders, h3RecvHeader, h3EndHeaders, h3RecvData,
//     h3EndStream): called synchronously from ngtcp2_conn_read_pkt() within
//     readPacket() which acquires mtx_ at the top of the method

QuicStreamInfo* QuicSession::getOrCreateStream(int64_t stream_id) {
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        return it->second.get();
    }
    auto stream = std::make_unique<QuicStreamInfo>();
    stream->stream_id = stream_id;
    stream->state = QuicStreamState::Open;
    stream->opened_ts = nowLocked();
    auto* ptr = stream.get();
    streams_[stream_id] = std::move(stream);
    // Stream count went from 0 to nonzero — re-enable keepalive while in use.
    // Cheap no-op when streams_ was already non-empty.
    updateKeepAliveLocked();
    return ptr;
}

void QuicSession::markStreamComplete(int64_t stream_id) {
    auto it = streams_.find(stream_id);
    if (it != streams_.end() && !it->second->body_complete) {
        printd(5, "QuicSession::markStreamComplete() stream_id=" QLLD " body_size=%d status=%d dispatched=%d\n",
            (int64)stream_id, (int)it->second->body.size(), it->second->status_code,
            it->second->dispatched ? 1 : 0);
        it->second->state = QuicStreamState::Closed;
        it->second->body_complete = true;

        // If stream was dispatched via headers-only mode, the handler is reading DATA
        // incrementally. Keep stream in map for continued DATA accumulation; don't push
        // to completed_streams or erase. Wake controller-backed stream data waiters.
        if (it->second->dispatched) {
            printd(5, "QuicSession::markStreamComplete() stream_id=" QLLD " dispatched, keeping in map\n",
                (int64)stream_id);
            notifyStreamData();
            return;
        }

        // In headers-only mode, if headers are complete but the stream hasn't been
        // dispatched yet (e.g., HEADERS + DATA + END_STREAM arrived in one batch),
        // keep the stream in the map so takeHeadersReadyStreamCopy() can find it.
        if (headers_only_mode_ && it->second->headers_complete) {
            printd(5, "QuicSession::markStreamComplete() stream_id=" QLLD " headers-only mode, keeping in map\n",
                (int64)stream_id);
            return;
        }

        completed_streams_.push(stream_id);
        has_completed_streams_.store(true, std::memory_order_release);
        if (!is_server_) {
            notifyStreamData();
        }
    }
}

std::unique_ptr<QuicStreamInfo> QuicSession::takeCompletedStream() {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // Skip stream IDs that were cancelled (removed from streams_) after being
    // queued in completed_streams_.  cancelStream() erases from streams_ but
    // cannot efficiently remove from the middle of the queue.
    while (!completed_streams_.empty()) {
        int64_t stream_id = completed_streams_.front();
        completed_streams_.pop();
        auto it = streams_.find(stream_id);
        if (it != streams_.end()) {
            has_completed_streams_.store(!completed_streams_.empty(), std::memory_order_release);
            // a streaming response whose body is complete gets no more DATA: it is erased below, as a long-lived
            // session must not keep an entry for every streaming request it served
            if (it->second->connect_tunnel_active || (it->second->streaming && !it->second->body_complete)) {
                // a streaming response or client CONNECT tunnel whose headers were delivered and that has received
                // nothing since has nothing to deliver: the stream was queued more than once (when its headers
                // arrived, when setStreamStreaming() ran, or for DATA frames that an earlier entry already
                // delivered); an event without data would look like the response headers again (qore#7285, qore#9966)
                if (!is_server_ && it->second->headers_delivered
                        && it->second->body.empty() && it->second->error_message.empty()) {
                    continue;
                }
                it->second->headers_delivered = true;
                // CONNECT tunnel streams and streaming response streams must stay
                // in streams_ for continued DATA accumulation.  Clone essential
                // fields for the caller; move body and clear the original so the
                // next DATA chunk starts fresh.
                auto result = std::make_unique<QuicStreamInfo>();
                result->stream_id = it->second->stream_id;
                result->method = it->second->method;
                result->path = it->second->path;
                result->authority = it->second->authority;
                result->scheme = it->second->scheme;
                result->status_code = it->second->status_code;
                result->headers = it->second->headers;
                result->state = it->second->state;
                result->body_complete = it->second->body_complete;
                result->connect_protocol = it->second->connect_protocol;
                result->is_connect = it->second->is_connect;
                result->connect_tunnel_active = it->second->connect_tunnel_active;
                result->streaming = it->second->streaming;
                // Move body for incremental data delivery (client side)
                result->body = std::move(it->second->body);
                it->second->body.clear();
                return result;
            }
            ASYNC_IO_TRACE("QuicSession::takeCompletedStream ERASE session=%lld stream_id=%lld is_connect=%d\n",
                (long long)getSessionId(), (long long)it->first,
                (int)it->second->is_connect);
            auto result = std::move(it->second);
            if (result) {
                settleStreamCreditLocked(*result);
                saveClientSendSnapshotLocked(*result);
            }
            if (result->dispatched) {
                dispatched_stream_count_.fetch_sub(1,
                    std::memory_order_release);
            }
            streams_.erase(it);
            updateKeepAliveAfterStreamStateChangeLocked();
            if (!is_server_ && !application_releases_streams_) {
                // no more datagrams are taken for it if it has closed (datagramsEnded())
                notifyDatagramData();
            }
            return result;
        }
    }
    has_completed_streams_.store(false, std::memory_order_release);
    return nullptr;
}

bool QuicSession::hasCompletedStreams() const {
    bool rv = has_completed_streams_.load(std::memory_order_acquire);
#ifdef DEBUG
    // a test can hold the completed responses of clients, which then accumulate in the session (issue #5839)
    if (rv && !is_server_ && QoreHttpClientDrainDebug::get().hold.load(std::memory_order_acquire)) {
        size_t queued;
        {
            std::lock_guard<QuicSessionMutex> lock(mtx_);
            queued = completed_streams_.size();
        }
        QoreHttpClientDrainDebug::get().recordHeld(queued);
        return false;
    }
#endif
    return rv;
}

void QuicSession::setHeadersOnlyMode(bool v) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    headers_only_mode_ = v;
}

void QuicSession::setStreamCreditOnConsume(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        it->second->credit_on_consume = true;
    }
}

size_t QuicSession::creditConsumedStreamData(int64_t stream_id, size_t len) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto i = deferred_stream_credit_.find(stream_id);
    size_t take = (i == deferred_stream_credit_.end()) ? 0 : std::min(len, i->second);
#ifdef DEBUG
    if (len > take) {
        qore_dbg_stream_credit_stats.excess.fetch_add(len - take, std::memory_order_relaxed);
    }
#endif
    if (!take) {
        return 0;
    }
    if (!(i->second -= take)) {
        deferred_stream_credit_.erase(i);
    }
#ifdef DEBUG
    qore_dbg_stream_credit_credited(take);
#endif
    // a stream that has closed takes no stream credit
    if (conn_ && streams_.find(stream_id) != streams_.end()) {
        ngtcp2_conn_extend_max_stream_offset(conn_, stream_id, static_cast<uint64_t>(take));
        pending_write_.store(true, std::memory_order_release);
    }
    return take;
}

void QuicSession::setStreamHttpProgress(int64_t stream_id, std::shared_ptr<HttpClientProgress> progress) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        it->second->http_progress = std::move(progress);
    }
}

void QuicSession::setStreamStreaming(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        it->second->streaming = true;
        // the response headers are delivered when they arrive (see h3EndHeadersCallback()); if they arrived before
        // the stream was marked and have not been delivered yet, they are delivered now, with any data received
        // (qore#7285, qore#9966)
        if (!is_server_ && it->second->headers_complete && !it->second->headers_delivered) {
            completed_streams_.push(stream_id);
            has_completed_streams_.store(true, std::memory_order_release);
        }
    }
}

void QuicSession::setRecordResponseHeaderEvents(bool v) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    record_response_header_events_ = v;
}

void QuicSession::recordResponseHeaderEvent(const QuicStreamInfo& stream) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!record_response_header_events_ || is_server_) {
        return;
    }
    pending_header_events_.push_back({stream.stream_id, stream.status_code, stream.headers});
}

void QuicSession::takeResponseHeaderEvents(std::vector<QuicResponseHeaderEvent>& out) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (pending_header_events_.empty()) {
        return;
    }
    for (auto& event : pending_header_events_) {
        out.push_back(std::move(event));
    }
    pending_header_events_.clear();
}

bool QuicSession::getClientStreamSendProgress(int64_t stream_id, int64_t& tx_bytes_out,
        bool& fin_written_out, int64_t& fin_written_us_out, bool erase, int64_t* rx_bytes_out) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it != streams_.end() && it->second) {
        tx_bytes_out = static_cast<int64_t>(it->second->tx_bytes);
        fin_written_out = it->second->fin_written;
        fin_written_us_out = it->second->fin_written_us;
        if (rx_bytes_out) {
            *rx_bytes_out = it->second->getClientRecvBytes();
        }
        if (erase) {
            it->second->send_progress_consumed = true;
            client_send_snapshots_.erase(stream_id);
        }
        return true;
    }
    auto sit = client_send_snapshots_.find(stream_id);
    if (sit != client_send_snapshots_.end()) {
        tx_bytes_out = sit->second.tx_bytes;
        fin_written_out = sit->second.fin_written;
        fin_written_us_out = sit->second.fin_written_us;
        if (rx_bytes_out) {
            *rx_bytes_out = sit->second.rx_bytes;
        }
        if (erase) {
            client_send_snapshots_.erase(sit);
        }
        return true;
    }
    tx_bytes_out = 0;
    fin_written_out = false;
    fin_written_us_out = 0;
    if (rx_bytes_out) {
        *rx_bytes_out = 0;
    }
    return false;
}

bool QuicSession::serveFastRoute(QuicStreamInfo& stream) {
    if (!fast_ctx_) {
        return false;
    }
    HttpFastContext::Snapshot fast = fast_ctx_->get();
    if (!fast.routes) {
        return false;
    }

#ifndef NDEBUG
    // debug builds: Qore code and blocking waits assert if reached from here
    FastRouteScope fast_route_scope;
#endif

    // the request as the core sees it: a view of the stream's strings (which outlive the call)
    HttpFastRequestView view;
    view.method = stream.method;
    view.path = stream.path;
    view.http_version = "3";
    auto find = [&stream](const char* name) -> const std::vector<std::string>* {
        auto i = stream.headers.find(name);
        return i == stream.headers.end() ? nullptr : &i->second;
    };
    if (const std::vector<std::string>* v = find("content-length")) {
        if (v->size() != 1) {
            // repeated: not a request for a fast route
            return false;
        }
        view.content_length = std::string_view((*v)[0]);
    }
    if (const std::vector<std::string>* v = find("connection")) {
        view.connection = v->empty() ? std::string_view() : std::string_view((*v)[0]);
    }
    view.has_transfer_encoding = find("transfer-encoding") != nullptr;
    view.has_expect = find("expect") != nullptr;
    view.has_upgrade = find("upgrade") != nullptr || find("http2-settings") != nullptr;
    // a target that the normal path refuses with 400 (qore#6554)
    view.invalid_text = !qore_http_target_text_valid(stream.path.data(), stream.path.size());

    HttpFastFallback why;
    std::shared_ptr<const HttpFastResponse> response = fast.routes->matchH2(view, why);
    if (!response) {
        return false;
    }

    int us;
    int64 epoch_s = q_epoch_us(us);
    const std::string& body = response->getBody();
    // the response to a HEAD request has the headers of the response to a GET request (with its content-length), and no
    // body (RFC 9110 section 9.3.2)
    const size_t body_size = stream.method == "HEAD" ? 0 : body.size();
    ExceptionSink xs;
    if (submitResponse(stream.stream_id, response->getCode(), response->getH2Headers(epoch_s, fast.extra.get()), body.data(),
            body_size, &xs) || xs) {
        // the stream could not be answered here: the normal path takes it (the exception is dropped)
        xs.clear();
        return false;
    }
    stream.fast_served = true;
    return true;
}

std::unique_ptr<QuicStreamInfo> QuicSession::takeHeadersReadyStreamCopy() {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    for (auto& [id, info] : streams_) {
        if (info->headers_complete && !info->dispatched && !info->fast_served) {
            // Copy stream info for the caller (headers, method, path, etc.)
            auto copy = std::make_unique<QuicStreamInfo>(*info);
            // Clear body on the COPY: any DATA that arrived with HEADERS stays
            // in the original for takeStreamData()/readQuicStreamDataBlock() to return.
            copy->body.clear();
            dispatched_requests_.emplace(id, false);
            info->dispatched = true;
            // Pin the session in the socket's session map until the handler
            // calls cleanupStream (or the stream is otherwise erased).  See
            // hasHandlerStreams() for the race this prevents.
            dispatched_stream_count_.fetch_add(1, std::memory_order_release);

            printd(5, "QuicSession::takeHeadersReadyStreamCopy() stream_id=" QLLD "\n", (int64)id);
            return copy;
        }
    }
    return nullptr;
}

QoreHashNode* QuicSession::getStreamTrailers(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second->trailers.empty()) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    for (const auto& i : it->second->trailers) {
        if (i.second.size() == 1) {
            // a field value that is not valid UTF-8 is obs-text, given in ISO-8859-1 (qore#6554)
            rv->setKeyValue(i.first.c_str(), qore_http_field_value_string(i.second[0].data(), i.second[0].size()),
                nullptr);
        } else {
            ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
            for (const auto& v : i.second) {
                l->push(qore_http_field_value_string(v.data(), v.size()), nullptr);
            }
            rv->setKeyValue(i.first.c_str(), l.release(), nullptr);
        }
    }
    return rv.release();
}

bool QuicSession::isStreamComplete(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return true;  // Stream not found, treat as complete
    }
    return it->second->body_complete;
}

bool QuicSession::isStreamFullyAcked(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return isClosedStreamLocked(stream_id);
}

std::string QuicSession::describeClosedStreamLocked(int64_t stream_id) const {
    auto pit = peer_reset_streams_.find(stream_id);
    if (pit == peer_reset_streams_.end()) {
        return "closed";
    }
    // a STOP_SENDING without an error is recorded with H3_NO_ERROR (recordPeerStopSending())
    if (pit->second == NGHTTP3_H3_NO_ERROR) {
        return "the peer stopped reading it";
    }
    char buf[96];
    snprintf(buf, sizeof(buf), "the peer reset it with HTTP/3 error code 0x%" PRIx64, pit->second);
    return buf;
}

void QuicSession::removeClosedStream(int64_t stream_id) {
    releaseStreamRecords(stream_id);
}

void QuicSession::releaseStream(int64_t stream_id) {
    // released after the lock, which a caller can hold too (cleanupStream())
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // first, so that no datagram is taken for the stream after those that are kept are dropped
    application_streams_.erase(stream_id);
    releaseStreamRecords(stream_id);
    releaseCloseRecordLocked(stream_id);
    if (!is_server_) {
        // a Queue that the application registered itself and did not unregister; one that is registered after this is
        // released at once (registerDatagramQueue())
        ended.queue = takeDatagramRegistration(stream_id);
    }
    dropDatagrams(stream_id);
    // a thread that waits for the datagrams of the stream (datagramsEnded())
    notifyDatagramData();
}

void QuicSession::releaseCloseRecordLocked(int64_t stream_id) {
    auto it = ws_close_records_.find(stream_id);
    if (it == ws_close_records_.end()) {
        return;
    }
    it->second->setStreamReleased();
    // also those of streams that were released before, whose connection has gone since without ending its stream
    for (auto i = ws_close_records_.begin(); i != ws_close_records_.end();) {
        if (i->second->isStreamReleased() && !isCloseRecordInUse(i->second)) {
            i = ws_close_records_.erase(i);
        } else {
            ++i;
        }
    }
}

void QuicSession::releaseStreamRecordsLocked(int64_t stream_id) {
    locally_cancelled_streams_.erase(stream_id);
    // a reset can still arrive while ngtcp2 has the stream open (a client's RESET_STREAM answering this server's
    // STOP_SENDING, for example): its record is released when ngtcp2 closes the stream
    if (open_bidi_streams_.count(stream_id)) {
        released_open_streams_.insert(stream_id);
        // so is that of a reset by the client which has arrived already: ngtcp2 closes the stream only when the client
        // acknowledges the server's own RESET_STREAM, and a listener registered until then learns of the reset here
        auto pit = peer_reset_streams_.find(stream_id);
        if (is_server_ && pit != peer_reset_streams_.end() && pit->second != NGHTTP3_H3_NO_ERROR) {
            return;
        }
    }
    peer_reset_streams_.erase(stream_id);
}

void QuicSession::releaseStreamRecords(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    releaseStreamRecordsLocked(stream_id);
#ifdef DEBUG
    if (!is_server_) {
        qore_dbg_quic_client_stream_call("release", getSessionId(), stream_id);
    }
#endif
}

bool QuicSession::isBidiStreamOpen(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return open_bidi_streams_.count(stream_id) > 0;
}

uint64_t QuicSession::getBytesInFlight() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return 0;
    }
    ngtcp2_conn_info cinfo;
    ngtcp2_conn_get_conn_info(conn_, &cinfo);
    return cinfo.bytes_in_flight;
}

#ifdef DEBUG
bool QuicSession::isSendIdle() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return true;
    }
    if (pending_write_.load(std::memory_order_acquire)) {
        return false;
    }
    for (const auto& [sid, sbd] : streaming_body_data_) {
        if (!sbd.data.empty() || !sbd.sent_bufs.empty()) {
            return false;
        }
    }
    ngtcp2_conn_info cinfo;
    ngtcp2_conn_get_conn_info(conn_, &cinfo);
    return cinfo.bytes_in_flight == 0;
}

bool QuicSession::getPacketCounts(uint64_t& sent, uint64_t& lost) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return false;
    }
    ngtcp2_conn_info cinfo;
    ngtcp2_conn_get_conn_info(conn_, &cinfo);
    sent = cinfo.pkt_sent;
    lost = cinfo.pkt_lost;
    return true;
}

bool QuicSession::getConnectionDataLeft(uint64_t& bytes) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return false;
    }
    bytes = ngtcp2_conn_get_max_data_left(conn_);
    return true;
}

bool QuicSession::isConnectionWindowUsed() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_ || ngtcp2_conn_get_max_data_left(conn_)) {
        return false;
    }
    ngtcp2_conn_info cinfo;
    ngtcp2_conn_get_conn_info(conn_, &cinfo);
    return cinfo.bytes_in_flight == 0;
}
#endif

void QuicSession::creditConnectionLocked(uint64_t bytes, [[maybe_unused]] BodyCredit kind) {
    assert(conn_);
    ngtcp2_conn_extend_max_offset(conn_, bytes);
#ifdef DEBUG
    if (is_server_) {
        QoreDbgQuicBodyCreditStats& s = qore_dbg_quic_body_credit_stats;
        (kind == BodyCredit::Arrival ? s.arrival : kind == BodyCredit::Read ? s.read : s.removal).fetch_add(
            static_cast<int64_t>(bytes), std::memory_order_relaxed);
    }
#endif
}

bool QuicSession::creditWaitingStream(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || !it->second->dispatched || it->second->conn_credit_on_arrival) {
        return false;
    }
    QuicStreamInfo& stream = *it->second;
    // the credit of what has arrived; the stream gets its own when the data is read
    uint64_t credit = stream.uncredited.take();
    stream.uncredited.add(credit);
    stream.conn_credit_on_arrival = true;
    if (!credit || !conn_ || ngtcp2_conn_in_closing_period(conn_) || ngtcp2_conn_in_draining_period(conn_)) {
        return false;
    }
    creditConnectionLocked(credit, BodyCredit::Arrival);
    // MAX_DATA is written on the next I/O cycle
    pending_write_.store(true, std::memory_order_release);
    return true;
}

bool QuicSession::settleStreamCreditLocked(QuicStreamInfo& stream) {
    uint64_t credit = stream.uncredited.take();
    // a connection that is gone or ending sends no credit any more, and one that got it when the data arrived has it
    if (!credit || stream.conn_credit_on_arrival || !conn_ || ngtcp2_conn_in_closing_period(conn_)
            || ngtcp2_conn_in_draining_period(conn_)) {
        return false;
    }
    creditConnectionLocked(credit, BodyCredit::Removal);
    // MAX_DATA is written on the next I/O cycle
    pending_write_.store(true, std::memory_order_release);
    return true;
}

void QuicSession::creditBidiStreamLocked() {
    assert(is_server_);
    if (!conn_ || ngtcp2_conn_in_closing_period(conn_) || ngtcp2_conn_in_draining_period(conn_)) {
        return;
    }
    ngtcp2_conn_extend_max_streams_bidi(conn_, 1);
    ++client_bidi_stream_limit_;
    // MAX_STREAMS is written on the next I/O cycle
    pending_write_.store(true, std::memory_order_release);
}

bool QuicSession::endRequestDispatchLocked(int64_t stream_id) {
    auto it = dispatched_requests_.find(stream_id);
    if (it == dispatched_requests_.end()) {
        return false;
    }
    bool closed = it->second;
    dispatched_requests_.erase(it);
    if (closed) {
        creditBidiStreamLocked();
    }
    return closed;
}

bool QuicSession::cleanupStream(int64_t stream_id) {
    // the stream credit that a frame state's hook grants when its stream ends wakes the I/O thread after the
    // session's locks are released (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral;
    // released after the lock
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<QuicSessionMutex> lock(mtx_);
#ifdef DEBUG
    // dbg_quic_wait_session() (qore#9740)
    ON_BLOCK_EXIT([] { qore_dbg_quic_notify_idle_waiters(); });
#endif
    // the dispatch of the stream has returned, also of one that the I/O thread cancelled meanwhile (qore#9740)
    engine_cancelled_streams_.erase(stream_id);
    // the client can have the next stream, if the request's stream has closed already
    bool queued_frame = endRequestDispatchLocked(stream_id);
    // a tunnel that was cancelled or reset while its dispatch ran: what the dispatch registered since is ended too; the
    // caller wakes the I/O thread, which releases the poll operation's registrations
    if (auto ct = cancelled_server_tunnels_.find(stream_id);
            ct != cancelled_server_tunnels_.end() && !ct->second.returned) {
        if (open_bidi_streams_.count(stream_id)) {
            ct->second.returned = true;
        } else {
            cancelled_server_tunnels_.erase(ct);
        }
        endConnectRegistrationsLocked(stream_id);
        releaseServerTunnelLocked(stream_id);
        return true;
    }
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        // RFC 9220: active extended-CONNECT tunnels (WebSocket, CONNECT-UDP,
        // etc.) use the stream bidirectionally — the handler thread that
        // processed the CONNECT request has exited the dispatch scope, but
        // the peer can still send data indefinitely.  Keep the stream in
        // streams_ so incoming DATA frames are routed to the frame
        // state / queue instead of silently discarded in
        // h3RecvDataCallback's `streams_.end()` branch.  The stream will
        // be reclaimed later via streamCloseCallback or h3EndStreamCallback.
        const bool cta = it->second->connect_tunnel_active;
        const bool isc = it->second->is_connect;
        // on the server, the record of a tunnel whose stream has closed is released now (qore#7786); one whose stream
        // is still open is released when the stream closes (streamCloseCallback())
        if (cta && is_server_ && it->second->tunnel_closed) {
            ASYNC_IO_TRACE("QuicSession::cleanupStream ERASE_CLOSED_TUNNEL session=%lld stream_id=%lld\n",
                (long long)getSessionId(), (long long)stream_id);
            eraseClosedServerTunnelLocked(it);
            return queued_frame;
        }
        if (cta && is_server_) {
            it->second->tunnel_released = true;
        }
        if (cta) {
            ASYNC_IO_TRACE("QuicSession::cleanupStream KEEP_CONNECT_TUNNEL session=%lld stream_id=%lld\n",
                (long long)getSessionId(), (long long)stream_id);
            printd(5, "QuicSession::cleanupStream() stream_id=" QLLD
                " preserving active CONNECT tunnel\n", (int64)stream_id);
            // Active CONNECT tunnel — leave everything in place:
            // - streams_ entry so h3RecvDataCallback can route incoming DATA
            // - connect_stream_queues_ / connect_stream_frame_states_ so the
            //   delivery path still has a sink for inbound tunnel bytes
            // All of this is reclaimed later via streamCloseCallback /
            // h3EndStreamCallback / session destruction when the peer
            // actually closes the tunnel.
            return queued_frame;
        }
        ASYNC_IO_TRACE("QuicSession::cleanupStream ERASE session=%lld stream_id=%lld is_connect=%d connect_tunnel_active=%d\n",
            (long long)getSessionId(), (long long)stream_id,
            (int)isc, (int)cta);
        printd(5, "QuicSession::cleanupStream() stream_id=" QLLD " removing dispatched stream\n",
            (int64)stream_id);
        // The handler is done with the request, so the rest of an unfinished request is never read: ask the
        // client to stop sending (RFC 9114 section 4.1.2).  H3_NO_ERROR, because the server answers the request
        // and the client must not discard the response.  Without this, a client that does not finish its request
        // leaves the stream half-open on both sides, where it counts against the connection's stream limit until
        // the connection closes: after QUIC_INITIAL_MAX_STREAMS_BIDI such requests, no other request can be
        // opened on the connection.
        if (is_server_ && !isc && !it->second->body_complete && !it->second->body_too_large) {
            stopReadingStreamLocked(stream_id);
            queued_frame = true;
        }
        if (settleStreamCreditLocked(*it->second)) {
            queued_frame = true;
        }
        bool notify_data = false;
        if (it->second) {
            saveClientSendSnapshotLocked(*it->second);
        }
        if (it->second->dispatched) {
            dispatched_stream_count_.fetch_sub(1,
                std::memory_order_release);
            notify_data = true;
        }
        streams_.erase(it);
        updateKeepAliveAfterStreamStateChangeLocked();
        if (notify_data) {
            notifyStreamData();
        }
    }
    dropDatagrams(stream_id);
    // no more datagrams are taken for a released stream (canTakeDatagramLocked())
    if (is_server_) {
        endDatagramQueue(stream_id, ended);
    }
    // Non-CONNECT stream cleanup path: deregister Queue / frame state and
    // release references — handler has exited.
    {
        // released after the lock
        EndedQuicConsumer consumer(mtx_);
        std::lock_guard<std::mutex> lg(connect_data_mutex_);
        auto qit = connect_stream_queues_.find(stream_id);
        if (qit != connect_stream_queues_.end()) {
            // the stream credit of the data that the queue had no room for is granted, as the data is discarded,
            // and sent by the I/O thread, which the caller wakes (issue #5877)
            uint64_t credit = finishConnectQueueLocked(qit->second, consumer);
            connect_stream_queues_.erase(qit);
            if (credit && conn_) {
                grantConnectQueueCreditLocked(stream_id, credit);
                queued_frame = true;
            }
        }
        // if ours is the last reference, the frame state's destructor releases its Queue reference too
        auto fit = connect_stream_frame_states_.find(stream_id);
        if (fit != connect_stream_frame_states_.end()) {
            consumer.frame_state = std::move(fit->second);
            connect_stream_frame_states_.erase(fit);
        }
        eraseConnectStreamDataLocked(stream_id);
    }
    // the handler is done with the stream, so it sends nothing more on it: the record of a reset by the peer is not
    // needed any more (handlers that outlive their streams learn of resets from takePendingPeerResetReports())
    releaseStream(stream_id);
    return queued_frame;
}

void QuicSession::endConnectRegistrationsLocked(int64_t stream_id) {
    // released after connect_data_mutex_
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<std::mutex> lg(connect_data_mutex_);
    // Push NOTHING sentinel to registered Queue if still active, then release ref
    auto qit = connect_stream_queues_.find(stream_id);
    if (qit != connect_stream_queues_.end()) {
        // the data that waits for room is pushed first, then the end (issue #5877)
        endConnectQueueLocked(qit->second, ended);
        connect_stream_queues_.erase(qit);
        printd(5, "QuicSession::endConnectRegistrationsLocked() stream_id=" QLLD
            " pushed sentinel to Queue\n", (int64)stream_id);
    }
    // Drop frame-state registration (if any); push a NOTHING sentinel onto its msg_queue first so the handler notices
    // the end of the stream even without a WS close frame.  The last shared_ptr ref (when h3RecvDataCallback's local
    // copy goes out of scope) releases the msg_queue via the frame state's destructor.
    auto fit = connect_stream_frame_states_.find(stream_id);
    if (fit != connect_stream_frame_states_.end()) {
        fit->second->pushCloseSentinel();
        ended.frame_state = std::move(fit->second);
        connect_stream_frame_states_.erase(fit);
    }
    // Clean up fallback buffer — only erase if empty (data may still be needed by readConnectStreamData callers)
    auto cit = connect_stream_data_.find(stream_id);
    if (cit != connect_stream_data_.end() && cit->second.empty()) {
        eraseConnectStreamDataLocked(stream_id);
    }
}

void QuicSession::releaseServerTunnelLocked(int64_t stream_id) {
    {
        std::lock_guard<std::mutex> lg(connect_data_mutex_);
        // the data that no consumer took: the tunnel has ended and its handler has returned
        eraseConnectStreamDataLocked(stream_id);
    }
    // the stream's record of a reset by the peer is released as for every stream that the application is done with,
    // so that the session's records stay bounded by the streams it has open (qore#7750): a later send on the tunnel
    // reports the reset as long as the stream is open, and the stream as closed after that
    releaseStream(stream_id);
    // the H3 server poll operation releases its registrations of the stream (qore#7802); a failure to record it only
    // leaves them to the close of the session, as before
    try {
        released_server_tunnels_.push_back(stream_id);
    } catch (const std::bad_alloc&) {
    }
}

void QuicSession::endServerTunnelLocked(int64_t stream_id, bool returned, bool cancelled) {
    assert(is_server_);
    // recorded while the stream is open or its dispatch runs; a failure to record it only leaves the registrations of a
    // tunnel whose dispatch runs to the close of the session
    if (!returned || open_bidi_streams_.count(stream_id)) {
        try {
            cancelled_server_tunnels_[stream_id] = {returned, cancelled};
        } catch (const std::bad_alloc&) {
        }
    }
    // ngtcp2 closes the stream only when the client has ended its side and acknowledged the reset, which a client need
    // not do, so nothing of the tunnel waits for that
    endConnectRegistrationsLocked(stream_id);
    if (returned) {
        releaseServerTunnelLocked(stream_id);
    }
}

void QuicSession::eraseClosedServerTunnelLocked(StreamMap::iterator it) {
    assert(is_server_);
    int64_t stream_id = it->first;
    bool dispatched = it->second->dispatched;
    streams_.erase(it);
    // first, as the release below can run out of memory
    if (dispatched) {
        dispatched_stream_count_.fetch_sub(1, std::memory_order_release);
        notifyStreamData();
    }
    endConnectRegistrationsLocked(stream_id);
    releaseServerTunnelLocked(stream_id);
    updateKeepAliveAfterStreamStateChangeLocked();
}

void QuicSession::stopReadingStreamLocked(int64_t stream_id) {
    ASYNC_IO_TRACE("QuicSession::stopReadingStreamLocked session=%lld stream_id=%lld\n",
        (long long)getSessionId(), (long long)stream_id);
    if (h3_conn_) {
        nghttp3_conn_shutdown_stream_read(h3_conn_, stream_id);
    }
    // only a stream that ngtcp2 has open can be answered (and is released when ngtcp2 closes it)
    if (open_bidi_streams_.count(stream_id)) {
        stop_sending_streams_.insert(stream_id);
    }
    if (conn_) {
        int rv = ngtcp2_conn_shutdown_stream_read(conn_, 0, stream_id, NGHTTP3_H3_NO_ERROR);
        if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
            printd(1, "QuicSession::stopReadingStreamLocked() stream_id=" QLLD
                " ngtcp2_conn_shutdown_stream_read failed: %s\n", (int64)stream_id, ngtcp2_strerror(rv));
            return;
        }
        // STOP_SENDING is written on the next I/O cycle
        pending_write_.store(true, std::memory_order_release);
    }
}

bool QuicSession::isStreamBodyTooLarge(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    return it != streams_.end() && it->second->body_too_large;
}

const char* QuicSession::getStreamBodyIncompleteReason(int64_t stream_id, const char*& ended_by) const {
    ended_by = nullptr;
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        // a dispatched stream stays in the map until its handler cleans it up, so a stream that is gone was reset
        // or canceled before its body was read completely
        if (peer_reset_streams_.find(stream_id) != peer_reset_streams_.end()) {
            ended_by = "client";
            return "the client reset the stream";
        }
        return "the stream was closed";
    }
    const QuicStreamInfo& info = *it->second;
    if (info.fin_received || info.is_connect) {
        return nullptr;
    }
    if (info.stream_data_aborted) {
        ended_by = "server";
        return "the server stopped reading the stream";
    }
    if (info.stream_data_shutdown) {
        // the read was canceled with shutdownStreamRead(); its caller tells the cancel from the end of the body
        return nullptr;
    }
    if (info.peer_reset_received || info.peer_stop_sending) {
        ended_by = "client";
        return "the client reset the stream";
    }
    // the close of a connection closes no stream
    if (!info.body_complete && (isMarkedClosed() || isClosed())) {
        ended_by = "connection";
        return "the connection was closed";
    }
    return "the stream was closed";
}

int QuicSession::resetStream(int64_t stream_id) {
    // the stream credit that a frame state's hook grants when its stream ends wakes the I/O thread after the
    // session's locks are released (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral;
    // released after the lock
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    printd(5, "QuicSession::resetStream() stream_id=" QLLD "\n", (int64)stream_id);
    int result = 0;
    bool tunnel = false;
    bool returned = false;
    if (h3_conn_) {
        nghttp3_conn_shutdown_stream_read(h3_conn_, stream_id);
    }
    if (conn_) {
        int rv = ngtcp2_conn_shutdown_stream_read(conn_, 0, stream_id,
            NGHTTP3_H3_REQUEST_CANCELLED);
        if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
            // Transport-level reset failed, but nghttp3 shutdown already ran
            // above.  Always clean up local state to avoid resource leaks —
            // the handler is done and stale entries would never be reclaimed.
            printd(1, "QuicSession::resetStream() ngtcp2_conn_shutdown_stream_read "
                "failed: %s (cleaning up local state anyway)\n", ngtcp2_strerror(rv));
            result = -1;
        }
    }
    // Always clean up local stream state regardless of transport-level errors
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        ASYNC_IO_TRACE("QuicSession::resetStream ERASE session=%lld stream_id=%lld is_connect=%d\n",
            (long long)getSessionId(), (long long)stream_id,
            (int)it->second->is_connect);
        settleStreamCreditLocked(*it->second);
        bool notify_data = false;
        if (it->second) {
            saveClientSendSnapshotLocked(*it->second);
        }
        if (it->second->dispatched) {
            dispatched_stream_count_.fetch_sub(1,
                std::memory_order_release);
            notify_data = true;
        }
        tunnel = is_server_ && it->second->connect_tunnel_active;
        // a tunnel counts as dispatched when its headers have ended (h3EndHeadersCallback()), also if its dispatch has
        // not started; no caller ends one between the two
        returned = it->second->tunnel_released || !it->second->dispatched;
        streams_.erase(it);
        updateKeepAliveAfterStreamStateChangeLocked();
        if (notify_data) {
            notifyStreamData();
        }
    }
    // Clean up any buffered extended-CONNECT tunnel data for this stream
    {
        std::lock_guard<std::mutex> cg(connect_data_mutex_);
        eraseConnectStreamDataLocked(stream_id);
    }
    dropDatagrams(stream_id);
    if (tunnel) {
        // no more datagrams are taken for it (canTakeDatagramLocked()); those of a request that is not a tunnel are
        // taken until its dispatch returns, which ends its Queue (cleanupStream())
        endDatagramQueue(stream_id, ended);
        // the caller wakes the socket's I/O thread, which also runs the reads that wait for its datagrams again
        endServerTunnelLocked(stream_id, returned, false);
        // the I/O thread releases the poll operation's registrations
        pending_write_.store(true, std::memory_order_release);
    }
    return result;
}



QoreValue QuicSession::takeStreamData(int64_t stream_id, bool& complete, bool* credit_due) {
    if (credit_due) {
        *credit_due = false;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        complete = true;  // Stream not found, treat as complete
        return QoreValue();
    }

    // Atomic: extract data AND check completion under one lock.
    // stream_data_shutdown is treated as EOF (clean complete) so a handler
    // blocked in readQuicStreamDataBlock unblocks with NOTHING when the
    // owning H3 op aborts during HttpServer.stop() — see
    // QuicSession::shutdownStreamReads().  Already-buffered body bytes are
    // still returned on this call; the next call (with empty body) reports
    // complete=true.
    // On a server, no more data arrives either once the client has reset the stream; ngtcp2 closes the stream later
    // than that, or never (issue #9817).  The caller tests the close of the connection, and
    // getStreamBodyIncompleteReason() tells it why the body ended.
    complete = it->second->body_complete || it->second->stream_data_shutdown
        || (is_server_ && it->second->peer_reset_received);

    if (it->second->body.empty()) {
        return QoreValue();  // NOTHING — caller checks 'complete' to decide next step
    }

    // Extract data with swap — avoids copy and releases vector memory
    std::vector<char> data;
    data.swap(it->second->body);
    size_t consumed = data.size();

    // Consumption-driven flow control: extend QUIC windows only when the handler
    // consumes data, not when it arrives. This naturally caps the buffer to the
    // initial flow control window (QUIC_SERVER_INITIAL_MAX_STREAM_DATA = 256KB)
    // and provides backpressure when the handler is slow.
    if (conn_ && it->second->streaming && !is_server_) {
        // a client streaming response was credited as it was received: the connection always, the stream unless
        // its credit is deferred until the data is consumed (issue #5820), which is now
        if (it->second->credit_on_consume && creditConsumedStreamData(stream_id, consumed) && credit_due) {
            *credit_due = true;
        }
    } else if (conn_) {
        // only the data received after the dispatch: the data before it was credited when it was received, and a second
        // credit for it would widen the connection's window for good (issue #9822)
        if (uint64_t credit = it->second->uncredited.take()) {
            ngtcp2_conn_extend_max_stream_offset(conn_, stream_id, credit);
            if (!it->second->conn_credit_on_arrival) {
                creditConnectionLocked(credit, BodyCredit::Read);
            }
            // Signal that MAX_STREAM_DATA/MAX_DATA frames need to be sent so the peer
            // can continue sending. Without this, the window update is delayed until
            // the next natural I/O cycle (timer or incoming packet).
            pending_write_.store(true, std::memory_order_release);
        }
    }

    SimpleRefHolder<BinaryNode> bin(new BinaryNode());
    bin->append(data.data(), data.size());
    return bin.release();
}

bool QuicSession::isHandshakeComplete() const {
    // No lock needed: handshake_completed_ is std::atomic<bool>
    return handshake_completed_.load(std::memory_order_acquire);
}

bool QuicSession::isClosed() const {
    return getCloseReason() != CloseReason::Open;
}

QuicSession::CloseReason QuicSession::getCloseReason() const {
    // idle_closed_ is checked first without acquiring the recursive mutex: it is
    // set by handleExpiryLocked() when ngtcp2 reports NGTCP2_ERR_IDLE_CLOSE, which
    // does NOT transition conn->state to CLOSING/DRAINING (see ngtcp2_conn.c:11221).
    // Without this check, idle H3 client connections would leak their UDP socket
    // forever because the controller's isClosed()-driven close path never fires.
    if (idle_closed_.load(std::memory_order_acquire)) {
        return peer_unresponsive_.load(std::memory_order_acquire) ? CloseReason::Unresponsive : CloseReason::Idle;
    }
    // a server connection dropped without CONNECTION_CLOSE (see dropped_) or a fatal ngtcp2 error is a local teardown
    if (dropped_.load(std::memory_order_acquire) || fatal_error_.load(std::memory_order_acquire)) {
        return CloseReason::LocalClose;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        // No conn — treat as a local-side teardown for caller error-code purposes.
        return CloseReason::LocalClose;
    }
    if (ngtcp2_conn_in_closing_period(conn_)) {
        return CloseReason::LocalClose;
    }
    if (ngtcp2_conn_in_draining_period(conn_)) {
        // a stateless reset puts the connection in its draining period as a CONNECTION_CLOSE does
        return stateless_reset_received_.load(std::memory_order_acquire) ? CloseReason::StatelessReset
            : CloseReason::PeerClose;
    }
    return CloseReason::Open;
}

int QuicSession::recvStatelessResetCallback(ngtcp2_conn* /* conn */, const ngtcp2_pkt_stateless_reset* /* sr */,
        void* user_data) {
    // ngtcp2 calls it only for a reset whose token is that of the server's connection ID; the connection then
    // drains (NGTCP2_ERR_DRAINING)
    static_cast<QuicSession*>(user_data)->stateless_reset_received_.store(true, std::memory_order_release);
#ifdef DEBUG
    // counted for dbg_quic_stateless_reset_counts(), which only a debug build has
    qore_dbg_quic_stateless_resets_received.fetch_add(1, std::memory_order_relaxed);
#endif
    return 0;
}

void QuicSession::markClosed() {
    closed_.store(true, std::memory_order_release);

    // Release the connection limit slot immediately when the session closes (idempotent)
    releaseConnectionSlot();

    // Wake the threads waiting for the peer's SETTINGS
    wakeSettingsWaiters();

    // Wake controller-backed stream data waiters.
    notifyStreamData();

    // Wake controller-backed waitForStreamDrain() poll operations.
    notifyStreamDrain();

    // the readers of datagrams: a connection that the peer closed has ended them before (endDatagrams())
    endDatagrams();
}

void QuicSession::endDatagrams() {
    // nothing more is sent on a closed connection, but the session stays while a handler uses it.  submitDatagram()
    // checks for the close with mtx_ held, so no datagram is added after this
    {
        decltype(pending_datagrams_) unsent;
        decltype(large_datagrams_) unsent_large;
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        unsent.swap(pending_datagrams_);
        unsent_large.swap(large_datagrams_);
        pending_datagram_bytes_ = 0;
    }

    // Wake handler threads blocked in Queue::get() on registered datagram queues
    // by pushing a NOTHING sentinel to each.  Consistent with the ChannelAction
    // / SseAction close semantics: sentinel = end-of-stream.  The registrations end with it, so that each gets one
    // end, also if this is called again or the stream ends later; a Queue registered from now on gets its end in
    // registerDatagramQueue()
    {
        std::unordered_map<int64_t, DatagramRegistration> ended;
        {
            std::lock_guard<std::mutex> lg(datagram_mutex_);
            ended.swap(datagram_qqueues_);
            for (auto& [sid, r] : ended) {
                pushDatagramEnd(*r.dq);
            }
            // no more datagrams arrive, so none need to be counted
            for (auto it = datagram_queue_info_.begin(); it != datagram_queue_info_.end();) {
                it->second.registrations = 0;
                it = forgetDatagramQueue(it);
            }
        }
        // after mtx_ if the caller holds it, as an idle close does (closeIdleLocked())
        for (auto& [sid, r] : ended) {
            mtx_.releaseUnlocked({r.queue, nullptr});
        }
    }

    // Also wake controller-backed datagram read waiters.
    notifyDatagramData();
}

void QuicSession::endReads() {
    assert(isClosed());
    if (reads_ended_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
#ifdef DEBUG
    if (is_server_) {
        // counted for dbg_quic_read_ends(), which only a debug build has, before a reader can see its end
        qore_dbg_quic_read_ends_close.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    endDatagrams();
    notifyStreamData();
}

#ifdef DEBUG
// see qore_quic_test_silent_server_close()
static std::atomic<bool> quic_test_silent_server_close_flag{false};

void qore_quic_test_silent_server_close(bool silent) {
    quic_test_silent_server_close_flag.store(silent, std::memory_order_release);
}
#endif

void QuicSession::writeQueuedFrames(QuicPacketBatch& packets) {
    assert(packets.empty());
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // what an inherited session has still to send is sent by the parent process: two packets with the same number must
    // not be sent (qore#10143)
    if (!conn_ || isInherited() || ngtcp2_conn_in_draining_period(conn_)
        || ngtcp2_conn_in_closing_period(conn_)) {
        return;
    }
#ifdef DEBUG
    // see writeConnectionClose()
    if (is_server_ && quic_test_silent_server_close_flag.load(std::memory_order_acquire)) {
        return;
    }
#endif
    // first, as for processTimerAndWrite()
    packets.swap(unsent_);

    // each packet holds the resets of many streams: the limit only ends the loop
    constexpr int MaxPackets = 64;
    ngtcp2_tstamp ts = nowLocked();
    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi{};
    int written = 0;
    while (written < MaxPackets) {
        // stream -1: no data of a stream
        ngtcp2_ssize nwrite = ngtcp2_conn_writev_stream(conn_, &ps.path, &pi, pkt_buf_, sizeof(pkt_buf_), nullptr,
            NGTCP2_WRITE_STREAM_FLAG_NONE, -1, nullptr, 0, ts);
        // nothing left, no room in the congestion window, too early for the pacing, or an error: the connection is
        // closed in any case
        if (nwrite <= 0) {
            break;
        }
        addWrittenPacketLocked(packets, static_cast<size_t>(nwrite), ps.path);
        ++written;
    }
    if (written) {
        last_tx_ts_ = ts;
        ngtcp2_conn_update_pkt_tx_time(conn_, ts);
    }
}

ssize_t QuicSession::writeConnectionClose(uint8_t* buf, size_t buflen) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // a session inherited from the parent process, which called fork(), is the parent's too: the peer is not told
    // that it ends (qore#10143)
    if (!conn_ || isInherited() || ngtcp2_conn_in_draining_period(conn_)
        || ngtcp2_conn_in_closing_period(conn_)) {
        return 0;
    }
#ifdef DEBUG
    // a test closes the server as a killed server process is: its client is not told
    if (is_server_ && quic_test_silent_server_close_flag.load(std::memory_order_acquire)) {
        return 0;
    }
#endif

    ngtcp2_path_storage ps;
    ngtcp2_path_storage_zero(&ps);
    ngtcp2_pkt_info pi{};

    // Prefer the locally recorded terminal error (set by recordLocalCloseErrorLocked() on NGTCP2_ERR_CRYPTO
    // or transport/fatal errors): ngtcp2_conn_get_ccerr2() returns only the *received* close error (NO_ERROR
    // when no CONNECTION_CLOSE was received from the peer; qore#8355).
    const ngtcp2_ccerr* ccerr = has_local_ccerr_ ? &local_ccerr_ : ngtcp2_conn_get_ccerr2(conn_);
    ngtcp2_ccerr default_ccerr;
    if (!ccerr) {
        ngtcp2_ccerr_default(&default_ccerr);
        ccerr = &default_ccerr;
    }

    ngtcp2_ssize nwrite = ngtcp2_conn_write_connection_close(
        conn_, &ps.path, &pi, buf, buflen, ccerr, nowLocked());
    return nwrite > 0 ? static_cast<ssize_t>(nwrite) : 0;
}

ngtcp2_ccerr QuicSession::getCloseError() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    ngtcp2_ccerr err;
    ngtcp2_ccerr_default(&err);
    if (conn_) {
        const ngtcp2_ccerr* ccerr = ngtcp2_conn_get_ccerr(conn_);
        if (ccerr) {
            err = *ccerr;
        }
    }
    return err;
}

QoreValue QuicSession::getPeerTlsAlertArg() const {
    if (getCloseReason() != CloseReason::PeerClose) {
        return QoreValue();
    }
    ngtcp2_ccerr err = getCloseError();
    if (err.type != NGTCP2_CCERR_TYPE_TRANSPORT || (err.error_code & ~0xffull) != NGTCP2_CRYPTO_ERROR) {
        return QoreValue();
    }
    QoreHashNode* arg = new QoreHashNode(autoTypeInfo);
    arg->setKeyValue("ssl_alert", static_cast<int64>(err.error_code & 0xff), nullptr);
    return arg;
}

std::string QuicSession::describeCloseError() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return std::string();
    }
    const ngtcp2_ccerr* ccerr = ngtcp2_conn_get_ccerr(conn_);
    return ccerr ? describeCloseError(*ccerr) : std::string();
}

std::string QuicSession::describeCloseError(const ngtcp2_ccerr& ccerr) {
    // RFC 9000 section 20.1
    static const char* transport_names[] = {
        "NO_ERROR", "INTERNAL_ERROR", "CONNECTION_REFUSED", "FLOW_CONTROL_ERROR", "STREAM_LIMIT_ERROR",
        "STREAM_STATE_ERROR", "FINAL_SIZE_ERROR", "FRAME_ENCODING_ERROR", "TRANSPORT_PARAMETER_ERROR",
        "CONNECTION_ID_LIMIT_ERROR", "PROTOCOL_VIOLATION", "INVALID_TOKEN", "APPLICATION_ERROR",
        "CRYPTO_BUFFER_EXCEEDED", "KEY_UPDATE_ERROR", "AEAD_LIMIT_REACHED", "NO_VIABLE_PATH",
    };
    // RFC 9114 section 8.1
    static const char* h3_names[] = {
        "H3_NO_ERROR", "H3_GENERAL_PROTOCOL_ERROR", "H3_INTERNAL_ERROR", "H3_STREAM_CREATION_ERROR",
        "H3_CLOSED_CRITICAL_STREAM", "H3_FRAME_UNEXPECTED", "H3_FRAME_ERROR", "H3_EXCESSIVE_LOAD", "H3_ID_ERROR",
        "H3_SETTINGS_ERROR", "H3_MISSING_SETTINGS", "H3_REQUEST_REJECTED", "H3_REQUEST_CANCELLED",
        "H3_REQUEST_INCOMPLETE", "H3_MESSAGE_ERROR", "H3_CONNECT_ERROR", "H3_VERSION_FALLBACK",
    };
    // RFC 8446 section 6 (the alerts of TLS 1.3, which QUIC uses); the TLS library does not name all of them
    // constant data of a plain aggregate, which is trivially destructible: no destructor of a function-local static
    // runs at the exit of the process (see examples/test/runner/test_teardown_statics.py)
    struct AlertName {
        int num;
        const char* name;
    };
    static constexpr AlertName alert_names[] = {
        {0, "close notify"}, {10, "unexpected message"}, {20, "bad record mac"}, {22, "record overflow"},
        {40, "handshake failure"}, {42, "bad certificate"}, {43, "unsupported certificate"},
        {44, "certificate revoked"}, {45, "certificate expired"}, {46, "certificate unknown"},
        {47, "illegal parameter"}, {48, "unknown CA"}, {49, "access denied"}, {50, "decode error"},
        {51, "decrypt error"}, {70, "protocol version"}, {71, "insufficient security"}, {80, "internal error"},
        {86, "inappropriate fallback"}, {90, "user canceled"}, {109, "missing extension"},
        {110, "unsupported extension"}, {112, "unrecognized name"}, {113, "bad certificate status response"},
        {115, "unknown PSK identity"}, {116, "certificate required"}, {120, "no application protocol"},
    };
    const unsigned long long code = static_cast<unsigned long long>(ccerr.error_code);
    char buf[160];
    switch (ccerr.type) {
        case NGTCP2_CCERR_TYPE_TRANSPORT:
            if ((code & ~0xffull) == NGTCP2_CRYPTO_ERROR) {
                int alert = static_cast<int>(code & 0xff);
                const char* alert_name = "unknown alert";
                for (const AlertName& an : alert_names) {
                    if (an.num == alert) {
                        alert_name = an.name;
                        break;
                    }
                }
                snprintf(buf, sizeof buf, "transport error 0x%llx (CRYPTO_ERROR: TLS alert %d: %s)", code, alert,
                    alert_name);
            } else if (code < sizeof transport_names / sizeof *transport_names) {
                snprintf(buf, sizeof buf, "transport error 0x%llx (%s)", code, transport_names[code]);
            } else {
                snprintf(buf, sizeof buf, "transport error 0x%llx", code);
            }
            break;
        case NGTCP2_CCERR_TYPE_APPLICATION:
            if (code >= 0x100 && code - 0x100 < sizeof h3_names / sizeof *h3_names) {
                snprintf(buf, sizeof buf, "application error 0x%llx (%s)", code, h3_names[code - 0x100]);
            } else {
                snprintf(buf, sizeof buf, "application error 0x%llx", code);
            }
            break;
        // the other types are set by ngtcp2 for a close that sends no CONNECTION_CLOSE frame
        case NGTCP2_CCERR_TYPE_VERSION_NEGOTIATION:
            snprintf(buf, sizeof buf, "version negotiation (error code 0x%llx)", code);
            break;
        case NGTCP2_CCERR_TYPE_IDLE_CLOSE:
            snprintf(buf, sizeof buf, "idle close (error code 0x%llx)", code);
            break;
        case NGTCP2_CCERR_TYPE_DROP_CONN:
            snprintf(buf, sizeof buf, "connection dropped (error code 0x%llx)", code);
            break;
        case NGTCP2_CCERR_TYPE_RETRY:
            snprintf(buf, sizeof buf, "retry (error code 0x%llx)", code);
            break;
        default:
            snprintf(buf, sizeof buf, "close type %d, error code 0x%llx", static_cast<int>(ccerr.type), code);
            break;
    }
    std::string desc(buf);
    if (ccerr.reason && ccerr.reasonlen) {
        // the phrase is the peer's text: it is quoted and given as printable ASCII only, so that it cannot break the
        // message or a log line
        const size_t max_len = 256;
        size_t len = std::min(ccerr.reasonlen, max_len);
        desc += ", reason \"";
        for (size_t i = 0; i < len; ++i) {
            uint8_t c = ccerr.reason[i];
            desc += (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') ? static_cast<char>(c) : '?';
        }
        if (ccerr.reasonlen > len) {
            desc += "...";
        }
        desc += '"';
    }
    return desc;
}

int QuicSession::cancelStream(int64_t stream_id, uint64_t app_error_code, ExceptionSink* xsink) {
    // the stream credit that a frame state's hook grants when its stream ends wakes the I/O thread after the
    // session's locks are released (HttpStreamWakeDeferral)
    HttpStreamWakeDeferral wake_deferral;
    // released after the lock
    EndedQuicConsumer ended(mtx_);
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!conn_) {
        xsink->raiseException("QUIC-ERROR", "cancelStream() called on closed QUIC connection");
        return -1;
    }

    // A client request cancelled before any response header (typically by its deadline) is the symptom
    // of a stalled connection; record the transport state so the stall can be diagnosed from the log
    if (!is_server_) {
        auto it = streams_.find(stream_id);
        if (it != streams_.end() && !it->second->headers_complete) {
            ngtcp2_conn_info cinfo;
            ngtcp2_conn_get_conn_info(conn_, &cinfo);
            uint64_t now = nowLocked();
            const QuicStreamInfo& si = *it->second;
            // log the path without its query string, which can carry credentials (e.g. an API key parameter)
            std::string path = si.path.substr(0, si.path.find('?'));
            auto ago = [now](uint64_t ts) -> long long {
                return ts ? static_cast<long long>((now - ts) / 1000000) : -1LL;
            };
            // the request's progress tells a request that never left (I/O loop, flow control) from one the
            // peer received but did not answer; last_write tells whether the I/O thread kept servicing the
            // connection
            qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: cancelling unanswered client stream %lld "
                "(%s %s) on session %lld after %lld ms: handshake_complete=%d req_tx=%llu req_acked=%llu "
                "fin_written=%d last_rx=%lld ms ago last_tx=%lld ms ago last_write=%lld ms ago pending_write=%d "
                "max_data_left=%llu cwnd_left=%llu pkt_sent=%llu pkt_recv=%llu pkt_lost=%llu "
                "bytes_in_flight=%llu cwnd=%llu smoothed_rtt=%lld ms loss_timer_in=%lld ms streams=%zu",
                (long long)stream_id, si.method.c_str(), path.c_str(), (long long)session_id_,
                ago(si.opened_ts), (int)isHandshakeComplete(),
                (unsigned long long)si.tx_bytes, (unsigned long long)si.acked_bytes, (int)si.fin_written,
                ago(last_rx_ts_), ago(last_tx_ts_), ago(last_write_attempt_ts_),
                (int)pending_write_.load(std::memory_order_acquire),
                (unsigned long long)ngtcp2_conn_get_max_data_left(conn_),
                (unsigned long long)ngtcp2_conn_get_cwnd_left(conn_),
                (unsigned long long)cinfo.pkt_sent, (unsigned long long)cinfo.pkt_recv,
                (unsigned long long)cinfo.pkt_lost, (unsigned long long)cinfo.bytes_in_flight,
                (unsigned long long)cinfo.cwnd, (long long)(cinfo.smoothed_rtt / 1000000),
                ngtcp2_conn_get_expiry(conn_) == UINT64_MAX ? -1LL
                    : (long long)(((int64_t)ngtcp2_conn_get_expiry(conn_) - (int64_t)now) / 1000000),
                streams_.size());
            if (!trace_ring_.empty() && trace_count_) {
                // the connection's last ngtcp2 events, oldest first
                std::string trace;
                size_t n = trace_count_ < trace_ring_.size() ? static_cast<size_t>(trace_count_)
                    : trace_ring_.size();
                size_t start = trace_count_ < trace_ring_.size() ? 0 : trace_pos_;
                for (size_t i = 0; i < n; ++i) {
                    trace += "\n  ";
                    trace += trace_ring_[(start + i) % trace_ring_.size()];
                }
                qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: last %zu ngtcp2 events of session %lld:%s", n,
                    (long long)session_id_, trace.c_str());
            }
        }
    }

#ifdef DEBUG
    // dbg_quic_next_cancel_resets_send_no_error(): only the sending side is reset, with H3_NO_ERROR, as by a peer
    // that ends its response with RESET_STREAM(H3_NO_ERROR) before the FIN (issue #8105);
    // dbg_quic_next_cancel_resets_send_only(): only the sending side is reset, with the cancel's error code (issue
    // #8113)
    bool dbg_send_only = qore_dbg_quic_next_cancel_resets_send_no_error.exchange(false);
    if (dbg_send_only) {
        app_error_code = NGHTTP3_H3_NO_ERROR;
    } else {
        dbg_send_only = qore_dbg_quic_next_cancel_resets_send_only.exchange(false);
    }
#else
    constexpr bool dbg_send_only = false;
#endif

    // Notify HTTP/3 layer first (must happen before ngtcp2 shutdown)
    if (h3_conn_) {
        nghttp3_conn_shutdown_stream_write(h3_conn_, stream_id);
        if (!dbg_send_only) {
            int rv = nghttp3_conn_shutdown_stream_read(h3_conn_, stream_id);
            if (rv != 0 && rv != NGHTTP3_ERR_STREAM_NOT_FOUND) {
                xsink->raiseException("QUIC-HTTP3-ERROR",
                    "nghttp3_conn_shutdown_stream_read failed: %s", nghttp3_strerror(rv));
                return -1;
            }
        }
    }

    // a cancelled body is not charged to its client any more (qore#7653)
    eraseBoundBody(stream_id);

    // Shutdown stream at QUIC transport layer (sends RESET_STREAM + STOP_SENDING, or RESET_STREAM alone for the
    // debug hook above)
    int rv = dbg_send_only
        ? ngtcp2_conn_shutdown_stream_write(conn_, 0, stream_id, app_error_code)
        : ngtcp2_conn_shutdown_stream(conn_, 0, stream_id, app_error_code);
    if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
        xsink->raiseException("QUIC-ERROR",
            "ngtcp2_conn_shutdown_stream failed: %s", ngtcp2_strerror(rv));
        return -1;
    }

    // Do NOT erase body_data_ here: nghttp3 may still hold nghttp3_vec pointers
    // into the body data buffer from h3ReadDataCallback().  Cleanup happens in
    // streamCloseCallback() after nghttp3_conn_close_stream() releases all
    // internal references.  Record the stream as locally cancelled (in
    // locally_cancelled_streams_ only while ngtcp2 still has the stream open so
    // cancelling an already-closed stream never leaks a record, and on
    // streaming_body_data_) so further sends/trailers are refused immediately
    // with QUIC-STREAM-CLOSED and drain waiters wake up (qore#9829).
    if (open_bidi_streams_.count(stream_id)) {
        locally_cancelled_streams_.insert(stream_id);
    }
    {
        auto sbit = streaming_body_data_.find(stream_id);
        if (sbit != streaming_body_data_.end()) {
            sbit->second.locally_cancelled = true;
        }
    }
    endSendRateWaitUnlocked(stream_id);
    // the threads that wait for room on the stream test it with mtx_ held, so when all below is done
    notifyStreamDrain();

    ASYNC_IO_TRACE("QuicSession::cancelStream ERASE session=%lld stream_id=%lld app_error=%llu\n",
        (long long)getSessionId(), (long long)stream_id,
        (unsigned long long)app_error_code);
    // a request that is refused has no dispatch that would return
    if (is_server_ && app_error_code == NGHTTP3_H3_REQUEST_REJECTED) {
        endRequestDispatchLocked(stream_id);
    }
    // Remove from tracking
    bool tunnel = false;
    bool returned = false;
    auto sit = streams_.find(stream_id);
    if (sit != streams_.end()) {
        if (sit->second) {
            settleStreamCreditLocked(*sit->second);
            saveClientSendSnapshotLocked(*sit->second);
        }
        if (sit->second->dispatched) {
            dispatched_stream_count_.fetch_sub(1,
                std::memory_order_release);
        }
        tunnel = is_server_ && sit->second->connect_tunnel_active;
        // see resetStream()
        returned = sit->second->tunnel_released || !sit->second->dispatched
            || app_error_code == NGHTTP3_H3_REQUEST_REJECTED;
        streams_.erase(sit);
    }
    // Signal that packets need to be written (RESET_STREAM frame), also if the release below runs out of memory
    pending_write_.store(true, std::memory_order_release);

#ifdef DEBUG
    if (!is_server_) {
        qore_dbg_quic_client_stream_call("cancel", getSessionId(), stream_id);
    }
#endif
    // nothing more is taken for the stream
    application_streams_.erase(stream_id);
    if (application_releases_streams_) {
        // what arrived before the cancel can be read until the application releases the stream; the records of its
        // resets are not needed any more, as nothing is sent on it after the cancel (qore#9829)
        releaseStreamRecordsLocked(stream_id);
    } else {
        dropDatagrams(stream_id);
        if (!tunnel) {
            noteCancelledRequestLocked(stream_id);
        }
    }
    endDatagramQueue(stream_id, ended);
    if (tunnel) {
        endServerTunnelLocked(stream_id, returned, true);
    } else if (auto ct = cancelled_server_tunnels_.find(stream_id); ct != cancelled_server_tunnels_.end()) {
        // resetStream() ended the tunnel before and erased its record; now nothing more is sent either
        ct->second.cancelled = true;
        // the client's answer to that reset: whether it arrived before this cancel makes no difference for a send
        peer_reset_streams_.erase(stream_id);
    }
    // a thread that waits for the datagrams of the stream (datagramsEnded()): a poll operation on the I/O thread that
    // cancels its stream wakes nothing itself
    notifyDatagramData();
    updateKeepAliveAfterStreamStateChangeLocked();

    return 0;
}

#ifdef DEBUG
QoreHashNode* QuicSession::dbgGetStreamRecordCounts() {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), nullptr);
    auto set = [&h](const char* key, size_t count) {
        h->setKeyValue(key, static_cast<int64>(count), nullptr);
    };
    set("streams", streams_.size());
    set("open_bidi_streams", open_bidi_streams_.size());
    set("released_open_streams", released_open_streams_.size());
    set("application_streams", application_streams_.size());
    set("cancelled_requests", cancelled_requests_.size());
    set("stop_sending_streams", stop_sending_streams_.size());
    set("peer_reset_streams", peer_reset_streams_.size());
    set("dispatched_requests", dispatched_requests_.size());
    set("locally_cancelled_streams", locally_cancelled_streams_.size());
    set("pending_peer_reset_reports", pending_peer_reset_reports_.size());
    set("response_send_watches", response_send_watches_.size());
    set("response_send_results", response_send_results_.size());
    set("completed_streams", completed_streams_.size());
    set("body_data", body_data_.size());
    set("streaming_body_data", streaming_body_data_.size());
    set("stream_input_streams", stream_input_streams_.size());
    set("bound_bodies", bound_bodies_.size());
    set("pending_datagrams", pending_datagrams_.size() + large_datagrams_.size());
    set("large_datagrams", large_datagrams_.size());
    set("pending_datagram_bytes", pending_datagram_bytes_);
    {
        std::lock_guard<std::mutex> lg(datagram_mutex_);
        set("datagram_queues", datagram_queues_.size());
        set("kept_datagrams", kept_datagrams_);
        set("kept_datagram_bytes", kept_datagram_bytes_);
        // as of now: the counts are brought up to date only when they are needed
        updateDatagramQueues();
        set("datagram_qqueues", datagram_qqueues_.size());
        set("datagram_queue_info", datagram_queue_info_.size());
        set("queued_datagram_bytes", queued_datagram_bytes_);
        set("dropped_datagrams", dropped_datagrams_);
    }
    set("cancelled_server_tunnels", cancelled_server_tunnels_.size());
    set("ws_close_records", ws_close_records_.size());
    return h.release();
}
#endif

// ===== HTTP/3 GOAWAY (Graceful Shutdown) =====

int QuicSession::submitShutdownNotice(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }
    // after the final GOAWAY, a notice would carry a larger identifier, which an endpoint must never send (RFC 9114
    // section 5.2); the final GOAWAY says more than the notice
    if (goaway_sent_.load(std::memory_order_acquire)) {
        return 0;
    }
#ifdef DEBUG
    // see writeConnectionClose()
    if (is_server_ && quic_test_silent_server_close_flag.load(std::memory_order_acquire)) {
        return 0;
    }
#endif
    int rv = nghttp3_conn_submit_shutdown_notice(h3_conn_);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to submit shutdown notice: %s",
                              nghttp3_strerror(rv));
        return -1;
    }
    pending_write_.store(true, std::memory_order_release);
    return 0;
}

int QuicSession::submitDrainNotice(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (drain_notice_sent_) {
        return 0;
    }
    drain_notice_sent_ = true;
    return submitShutdownNotice(xsink);
}

bool QuicSession::hasActiveApplicationStreams() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return hasActiveApplicationStreamsLocked();
}

bool QuicSession::hasOpenRequestStreams() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    return !open_bidi_streams_.empty();
}

int QuicSession::submitShutdown(ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!h3_conn_) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "HTTP/3 layer not initialized");
        return -1;
    }
    // the final GOAWAY is sent once: a later one would carry the stream ID after the last request received, which is
    // larger once a request has arrived after the first one, and an endpoint must never increase the identifier (RFC
    // 9114 section 5.2): the peer closes the connection with H3_ID_ERROR (nghttp3 asserts it in debug builds); the
    // server's graceful close (SocketQuicServerPollOperation::abort()) shuts down every session, also one that has
    // already been shut down
    if (goaway_sent_.load(std::memory_order_acquire)) {
        return 0;
    }
    int rv = nghttp3_conn_shutdown(h3_conn_);
    if (rv != 0) {
        xsink->raiseException("QUIC-HTTP3-ERROR", "failed to submit shutdown: %s",
                              nghttp3_strerror(rv));
        return -1;
    }
    // Note: goaway_sent_ is set eagerly before the GOAWAY frame is flushed
    // to the wire.  pending_write_ ensures the next I/O cycle writes the
    // queued nghttp3 data (including the GOAWAY frame) via writeStreams().
    goaway_sent_.store(true, std::memory_order_release);
    pending_write_.store(true, std::memory_order_release);
    return 0;
}

// ===== ngtcp2 Static Callbacks =====

ngtcp2_conn* QuicSession::getConnFromRef(ngtcp2_crypto_conn_ref* conn_ref) {
    auto* session = static_cast<QuicSession*>(conn_ref->user_data);
    return session->conn_;
}

void QuicSession::randCallback(uint8_t* dest, size_t destlen,
                               const ngtcp2_rand_ctx* /* rand_ctx */) {
    assert(destlen <= INT_MAX);
    if (quic_rand_bytes(dest, static_cast<int>(destlen)) != 1) {
        // Void return — cannot propagate errors.  Falling back to zeros would
        // produce predictable CIDs and tokens, so abort to avoid silent
        // security degradation.
        printd(0, "QuicSession::randCallback() FATAL: RAND_bytes failed for %zu bytes\n", destlen);
        abort();
    }
}

int QuicSession::getNewConnectionIdCallback(ngtcp2_conn* /* conn */,
                                            ngtcp2_cid* cid,
                                            uint8_t* token, size_t cidlen,
                                            void* user_data) {
    if (quic_rand_bytes(cid->data, static_cast<int>(cidlen)) != 1) {
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    cid->datalen = cidlen;

    // Register new CID with dispatcher for packet routing.
    // THREADING: dispatcher_ access is safe here — this callback is invoked from
    // ngtcp2_conn_writev_stream() or ngtcp2_conn_read_pkt(), both of which hold mtx_.
    auto* session = static_cast<QuicSession*>(user_data);

    // the token of a server's connection ID is derived from the listener's static key, as that of its initial one
    // (qore#6931); a client's, or one of a listener without the key, is random
    if (!session->is_server_ || !session->dispatcher_
            || !session->dispatcher_->makeStatelessResetToken(cid->data, cid->datalen, token)) {
        if (quic_rand_bytes(token, NGTCP2_STATELESS_RESET_TOKENLEN) != 1) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }
    if (session->dispatcher_) {
        try {
            std::string cid_str(reinterpret_cast<const char*>(cid->data), cid->datalen);
            session->dispatcher_->registerConnectionId(cid_str, session->session_id_);
        } catch (...) {
            // std::bad_alloc must not propagate through ngtcp2 C code
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }
    if (!session->is_server_) {
        // a spare connection ID of the client for the server (see serverSpareClientCidsLocked())
        try {
            session->client_cids_.push_back({std::string(reinterpret_cast<const char*>(cid->data), cid->datalen),
                false, false});
        } catch (...) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }

    return 0;
}

int QuicSession::recvStreamDataCallback(ngtcp2_conn* conn, uint32_t flags,
                                         int64_t stream_id, uint64_t /* offset */,
                                         const uint8_t* data, size_t datalen,
                                         void* user_data, void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);
    bool fin = (flags & NGTCP2_STREAM_DATA_FLAG_FIN) != 0;

    // data of the response: the peer received the request (see setPeerResponseTimeout())
    if (!session->is_server_) {
        session->endPeerResponseWaitLocked(stream_id);
    }

    // Track 0-RTT data reception on existing streams only (don't create entries
    // for HTTP/3 internal uni-streams — they never complete and would leak)
    if (flags & NGTCP2_STREAM_DATA_FLAG_0RTT) {
        auto it = session->streams_.find(stream_id);
        if (it != session->streams_.end()) {
            it->second->received_0rtt_data = true;
        }
    }

    // Forward to HTTP/3 layer if available
    if (session->h3_conn_) {
        printd(5, "recvStreamDataCallback() stream_id=" QLLD " datalen=%d fin=%d\n",
            (int64)stream_id, (int)datalen, fin);
        nghttp3_ssize nconsumed = nghttp3_conn_read_stream2(
            session->h3_conn_, stream_id, data, datalen,
            fin ? 1 : 0, ngtcp2_conn_get_timestamp(conn));

        ASYNC_IO_TRACE("QuicSession::recvStreamDataCallback session=%lld stream_id=%lld datalen=%zu fin=%d nconsumed=%lld\n",
            (long long)session->getSessionId(), (long long)stream_id, datalen, (int)fin,
            (long long)nconsumed);

        if (nconsumed < 0) {
            // Always surface H3 parse failures at WARN level — these close the
            // QUIC connection with no trace at the handler layer, so operators
            // need to see them in the normal server log rather than only via
            // the compile-time DEBUG_ASYNC_IO trace.  Include the first 64
            // bytes as hex so the root cause (e.g. missing ':path' leading
            // slash → -105 H3_MALFORMED_HTTP_HEADER) can be diagnosed from a
            // production log capture without enabling trace.
            char hex_buf[64 * 3 + 1];
            size_t dump_len = datalen < 64 ? datalen : 64;
            size_t pos = 0;
            for (size_t i = 0; i < dump_len && pos + 3 < sizeof(hex_buf); ++i) {
                int w = snprintf(hex_buf + pos, sizeof(hex_buf) - pos,
                    "%02x ", data[i]);
                if (w < 0) break;
                pos += static_cast<size_t>(w);
            }
            hex_buf[pos] = '\0';
            // the connection is closed on every error: nghttp3 documents that a negative return from
            // nghttp3_conn_read_stream2() means a connection error after which no nghttp3 API other than
            // nghttp3_conn_del() may be called (nghttp3.h), also for a malformed message, which RFC 9114 section 4.1.2
            // makes a stream error: nghttp3 has no state to go on with the stream or the connection after it.  Do not
            // reset only the stream here.  A server therefore never sends a malformed response, so that one stream's
            // handler cannot end its client's connection with the other streams on it (qoretechnologies/qore#7212):
            // see QuicSession::submitResponse(), submitResponseStreaming() and h3ReadDataCallback()
            qore_async_io_log(QORE_LOG_LEVEL_WARN,
                "QuicSession::recvStreamDataCallback nghttp3_conn_read_stream2 "
                "rejected stream: session=%lld stream_id=%lld err=%s datalen=%zu "
                "fin=%d first_%zu_bytes=[%s] — server will close the QUIC "
                "connection; typical cause is a non-compliant request header "
                "block from the peer (e.g. missing leading '/' in :path)",
                (long long)session->getSessionId(), (long long)stream_id,
                nghttp3_strerror(static_cast<int>(nconsumed)), datalen,
                (int)fin, dump_len, hex_buf);
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }

        // Extend flow control for frame overhead bytes (headers, frame
        // framing, etc.).  DATA payload flow control is handled separately
        // in h3RecvDataCallback().
        ngtcp2_conn_extend_max_stream_offset(conn, stream_id,
                                              static_cast<uint64_t>(nconsumed));
        ngtcp2_conn_extend_max_offset(conn, static_cast<uint64_t>(nconsumed));
    } else {
        // HTTP/3 not yet initialized — buffer the data for replay in setupHttp3()
        // Check running total and entry count to prevent unbounded accumulation (O(1) per packet)
        if (session->pre_h3_buffer_size_ + datalen > QUIC_MAX_PRE_H3_BUFFER
            || session->pre_h3_buffer_.size() >= QUIC_MAX_PRE_H3_ENTRIES) {
            printd(0, "QuicSession: pre-HTTP/3 buffer overflow: %zu + %zu > %zu (entries: %zu)\n",
                session->pre_h3_buffer_size_, datalen, QUIC_MAX_PRE_H3_BUFFER,
                session->pre_h3_buffer_.size());
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
        try {
            session->pre_h3_buffer_.push_back({
                stream_id,
                std::vector<uint8_t>(data, data + datalen),
                fin
            });
            session->pre_h3_buffer_size_ += datalen;
        } catch (...) {
            // std::bad_alloc must not propagate through ngtcp2 C code
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }

    return 0;
}

int QuicSession::ackedStreamDataOffsetCallback(ngtcp2_conn* /* conn */,
                                                int64_t stream_id,
                                                uint64_t /* offset */,
                                                uint64_t datalen,
                                                void* user_data,
                                                void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);
    if (session->h3_conn_) {
        int rv = nghttp3_conn_add_ack_offset(session->h3_conn_, stream_id, datalen);
        if (rv != 0) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }
    if (!session->is_server_) {
        auto it = session->streams_.find(stream_id);
        if (it != session->streams_.end()) {
            it->second->acked_bytes += datalen;
        }
        // the peer received the request's data (see setPeerResponseTimeout())
        session->endPeerResponseWaitLocked(stream_id);
    }
    return 0;
}

int QuicSession::streamCloseCallback(ngtcp2_conn* /* conn */, uint32_t flags,
                                      int64_t stream_id, uint64_t app_error_code,
                                      void* user_data, void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);
    // the end of a WebSocket frame state grants stream credit with the session's lock held: its wake-up is deferred,
    // as in h3RecvDataCallback()
    HttpStreamWakeDeferral wake_deferral(&session->connect_queue_wake_hash_, true);
    ASYNC_IO_TRACE("QuicSession::streamCloseCallback session=%lld stream_id=%lld flags=0x%x app_error=%llu\n",
        (long long)session->getSessionId(), (long long)stream_id, flags,
        (unsigned long long)app_error_code);
    printd(5, "QuicSession::streamCloseCallback() stream_id=" QLLD " flags=0x%x error_code=%llu\n",
        (int64)stream_id, flags, (unsigned long long)app_error_code);

    bool peer_reset = (flags & NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET)
        && app_error_code != NGHTTP3_H3_NO_ERROR;

    // a stream closes when the peer has acknowledged or answered what was sent on it: it received the request (see
    // setPeerResponseTimeout())
    if (!session->is_server_) {
        session->endPeerResponseWaitLocked(stream_id);
    }

    // a closed stream takes no more stream credit: the credit deferred until the data is consumed is settled
    // (issue #5820); data consumed later is reported in vain
    {
        auto dit = session->deferred_stream_credit_.find(stream_id);
        if (dit != session->deferred_stream_credit_.end()) {
#ifdef DEBUG
            qore_dbg_stream_credit_settled(dit->second);
#endif
            session->deferred_stream_credit_.erase(dit);
        }
    }

    try {
        if (session->h3_conn_) {
            if (!(flags & NGTCP2_STREAM_CLOSE_FLAG_APP_ERROR_CODE_SET)) {
                app_error_code = NGHTTP3_H3_NO_ERROR;
            }
            int rv = nghttp3_conn_close_stream(session->h3_conn_, stream_id, app_error_code);
            // STREAM_NOT_FOUND: stream was never registered with nghttp3
            // CLOSED_CRITICAL_STREAM: HTTP/3 critical uni streams (control, QPACK) cannot
            //   be closed; ngtcp2 may signal close for these during connection teardown
            if (rv != 0 && rv != NGHTTP3_ERR_STREAM_NOT_FOUND
                         && rv != NGHTTP3_ERR_H3_CLOSED_CRITICAL_STREAM) {
                return NGTCP2_ERR_CALLBACK_FAILURE;
            }
        }

        // the error code of a client stream whose response the peer reset is the code of its RESET_STREAM: ngtcp2
        // reports the first error code of the stream, which can be that of a STOP_SENDING that the peer sent before,
        // as a server that does not read the request does with H3_NO_ERROR (RFC 9114 section 4.1.2), or that of this
        // side's own reset (issue #8113)
        uint64_t reset_code = app_error_code;
        if (!session->is_server_) {
            auto sit = session->streams_.find(stream_id);
            if (sit != session->streams_.end()) {
                if (sit->second->peer_reset_received) {
                    reset_code = sit->second->peer_reset_error_code;
                    peer_reset = reset_code != NGHTTP3_H3_NO_ERROR;
                } else if (sit->second->fin_received) {
                    // RFC 9114 section 4.1: clients must not discard complete responses as a result of having their
                    // request terminated abruptly (e.g., server STOP_SENDING with an error code such as
                    // H3_REQUEST_CANCELLED before sending a complete response with FIN; issue #9821)
                    peer_reset = false;
                }
            }
        }

        // If the peer reset the stream with an error code, record the error
        // so the poll operation dispatches an error to the Promise/Future
        // instead of an empty "successful" response.  Without this, client
        // callers cannot distinguish "peer reset" from "empty response" —
        // leading to silent data loss.
        if (peer_reset) {
            auto sit = session->streams_.find(stream_id);
            if (sit != session->streams_.end() && sit->second->error_message.empty()) {
                char buf[128];
                if (!session->is_server_ && reset_code == NGHTTP3_H3_REQUEST_REJECTED) {
                    // the peer did not process the request (RFC 9114 section 4.1.1), so it can be sent again
                    snprintf(buf, sizeof(buf), "the peer rejected the request on stream %lld without processing it "
                        "(H3_REQUEST_REJECTED)", (long long)stream_id);
                    sit->second->request_rejected = true;
                } else {
                    snprintf(buf, sizeof(buf),
                        "peer reset stream (HTTP/3 error code 0x%llx)",
                        (unsigned long long)reset_code);
                }
                sit->second->error_message = buf;
            }
            // A peer STOP_SENDING is also reported here: ngtcp2 absorbs the frame,
            // resets our send side itself, and reports the outcome here with the
            // peer's application error code.  A client that abandons a long-lived
            // response stream (Server-Sent Events) while keeping the connection
            // for other requests looks exactly like this, so without the report
            // the stream's owner is never told and the server keeps writing into
            // a stream nobody reads.  With ngtcp2 1.24 and later, the peer's
            // STOP_SENDING and RESET_STREAM were recorded when they arrived
            // (recvStopSendingCallback(), streamResetCallback()), and the
            // application may have released the stream since: the stream's
            // records are not created again here, and an application error code
            // here without either frame is this side's own reset.
#if NGTCP2_VERSION_NUM < 0x011800
            session->recordPeerStreamReset(stream_id, app_error_code);
#endif
        } else if (!session->is_server_) {
            // a response that the peer reset with H3_NO_ERROR before its FIN is incomplete: it ends with an error, not
            // as a complete response (issue #8105); a reset without an error after the FIN, which a server may send
            // after its complete response to a request it did not read to the end (RFC 9114 section 4.1.2), leaves
            // the response complete
            auto sit = session->streams_.find(stream_id);
            if (sit != session->streams_.end() && sit->second->peer_reset_received && !sit->second->fin_received
                    && sit->second->error_message.empty()) {
                char buf[128];
                snprintf(buf, sizeof(buf), "peer reset stream before the end of the response (HTTP/3 error code "
                    "0x%llx)", (unsigned long long)NGHTTP3_H3_NO_ERROR);
                sit->second->error_message = buf;
            }
        }

        // Record that this stream is fully closed (all data ACKed by peer).
        // Poll operations check this via isStreamFullyAcked() to avoid
        // transitioning to SENT before retransmission can recover data
        // lost during connection migration.
        {
            std::lock_guard<QuicSessionMutex> lock(session->mtx_);
            if (auto oit = session->open_bidi_streams_.find(stream_id); oit != session->open_bidi_streams_.end()) {
                // no request of the stream was handed over, so nobody releases the record of its reset
                if (session->is_server_ && !oit->second) {
                    session->peer_reset_streams_.erase(stream_id);
                }
                session->open_bidi_streams_.erase(oit);
            }
            session->stop_sending_streams_.erase(stream_id);
            session->cancelled_requests_.erase(stream_id);
            // a cancelled tunnel whose dispatch still runs is released by cleanupStream()
            if (auto ct = session->cancelled_server_tunnels_.find(stream_id);
                    ct != session->cancelled_server_tunnels_.end() && ct->second.returned) {
                session->cancelled_server_tunnels_.erase(ct);
            }
            // the application released the stream before ngtcp2 closed it: a reset that arrived since is not needed
            if (session->released_open_streams_.erase(stream_id)) {
                session->peer_reset_streams_.erase(stream_id);
                session->locally_cancelled_streams_.erase(stream_id);
            }
        }

        // Report a watched response: ngtcp2 closes a stream without an application error only once the data
        // sent on it, including the FIN, has been acknowledged by the peer
        {
            std::lock_guard<QuicSessionMutex> lock(session->mtx_);
            if (session->response_send_watches_.erase(stream_id)) {
                session->response_send_results_.emplace_back(stream_id, !peer_reset);
            }
        }

        // Clean up body data
        session->body_data_.erase(stream_id);
        session->streaming_body_data_.erase(stream_id);
#ifdef DEBUG
        if (!session->is_server_) {
            session->dbg_stream_closed_.store(true, std::memory_order_release);
        }
#endif
        {
            std::lock_guard<QuicSessionMutex> lock(session->mtx_);
            session->endSendRateWaitUnlocked(stream_id);
        }
        session->responded_streams_.erase(stream_id);
        // a body that the I/O thread sends from an InputStream ends with its stream, so that it is released and
        // nothing more is sent to the closed stream (qore#7434; HTTP/2 does the same in onStreamCloseCallback())
        {
            std::lock_guard<QuicSessionMutex> lock(session->mtx_);
            auto iit = session->stream_input_streams_.find(stream_id);
            if (iit != session->stream_input_streams_.end()) {
                iit->second.eof = true;
            }
            // a bounded body ends with its stream (qore#7653)
            session->eraseBoundBody(stream_id);
        }

        // Clean up extended CONNECT tunnel data, Queue, and notify callback
        session->endConnectRegistrationsLocked(stream_id);

        // the datagrams of a stream without a record of its dispatch: no dispatch reads it, or the request had arrived
        // whole and was handed over with its record, so that its datagrams go here although the dispatch still runs;
        // those of others are dropped when the dispatch returns, and on a client when the application releases the
        // stream
        if (session->is_server_) {
            // released after mtx_, which the reader of the packets has locked
            EndedQuicConsumer ended(session->mtx_);
            session->endDatagramQueue(stream_id, ended);
            auto dit = session->streams_.find(stream_id);
            if (dit == session->streams_.end() || !dit->second->dispatched) {
                session->dropDatagrams(stream_id);
            }
        }

        // Wake controller-backed waitForStreamDrain() poll operations for this stream.
        session->notifyStreamDrain();
        // and those that wait for its datagrams (datagramsEnded()): one that ran before the packet that closes the stream
        // was processed would otherwise wait for the peer's next packet
        session->notifyDatagramData();

        // a stream that a fast route answered was never reported to Qore: nothing waits for it, and it is erased
        {
            auto fit = session->streams_.find(stream_id);
            if (fit != session->streams_.end() && fit->second->fast_served) {
                session->streams_.erase(fit);
                std::lock_guard<QuicSessionMutex> lock(session->mtx_);
                session->peer_reset_streams_.erase(stream_id);
            }
        }

        // Mark stream complete if it wasn't already (e.g. peer reset before
        // h3EndStreamCallback fired).  Without this, the stream would remain
        // in streams_ forever and callers waiting for it would hang.
        // NOTE: safe for uni-directional streams (control, QPACK) — markStreamComplete()
        // checks streams_.find() first, so unknown stream IDs are harmlessly skipped.
        {
            auto sit = session->streams_.find(stream_id);
            if (sit != session->streams_.end() && sit->second->is_connect) {
                // For CONNECT tunnel streams, set body_complete directly without
                // re-dispatching via markStreamComplete()
                sit->second->body_complete = true;
                // on the server, the record of a closed tunnel is released once its dispatch has returned
                // (cleanupStream()); it was kept for the life of the session before, so that the session never ended
                // after a drain or a GOAWAY (qore#7786)
                if (session->is_server_ && sit->second->connect_tunnel_active) {
                    if (sit->second->tunnel_released) {
                        session->eraseClosedServerTunnelLocked(sit);
                        sit = session->streams_.end();
                    } else {
                        sit->second->tunnel_closed = true;
                    }
                }
                // on the client, the close of a tunnel (also when the peer reset it without END_STREAM) ends it: the
                // stream is reported once more, so that takeCompletedStream() releases its record and the reader
                // gets the end of the stream, or the reset recorded above as an error (issue #5862)
                if (!session->is_server_ && sit->second->connect_tunnel_active) {
                    sit->second->connect_tunnel_active = false;
                    session->completed_streams_.push(stream_id);
                    session->has_completed_streams_.store(true, std::memory_order_release);
                    session->notifyStreamData();
                }
            } else {
                session->markStreamComplete(stream_id);
            }
        }
        session->updateKeepAliveAfterStreamStateChangeLocked();

        // Extend max remote bidi streams so the peer can open new ones: now, or when the dispatch of the request has
        // returned (endRequestDispatchLocked()); only for a request stream, not for one of the client's
        // unidirectional streams
        if (session->is_server_ && !(stream_id & 3)) {
            auto dit = session->dispatched_requests_.find(stream_id);
            if (dit != session->dispatched_requests_.end()) {
                dit->second = true;
            } else {
                session->creditBidiStreamLocked();
            }
        }
    } catch (...) {
        // std::bad_alloc (e.g. from markStreamComplete → completed_streams_.push)
        // must not propagate through ngtcp2 C code
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }

    return 0;
}

bool QuicSession::hasActiveApplicationStreamsLocked() const {
    return !streams_.empty()
        || !body_data_.empty()
        || !streaming_body_data_.empty()
        || !stream_input_streams_.empty();
}

void QuicSession::updateKeepAliveAfterStreamStateChangeLocked() {
    if (!hasActiveApplicationStreamsLocked()) {
        armKeepAliveCooldownLocked();
    }
    updateKeepAliveLocked();
}

int QuicSession::handshakeCompletedCallback(ngtcp2_conn* conn, void* user_data) {
    auto* session = static_cast<QuicSession*>(user_data);
    session->handshake_completed_.store(true, std::memory_order_release);

    // Configure keepalive based on peer's max_idle_timeout AND stream activity.
    // Mirrors curl's cf_ngtcp2_setup_keep_alive pattern: without an active
    // stream we leave keepalive disabled and let the peer's idle timer close
    // the connection naturally — otherwise idle client connections leak.
    // updateKeepAliveLocked() reads stream tracking state, so it must run under mtx_;
    // ngtcp2 holds the session lock for the duration of this callback.
    session->updateKeepAliveLocked();

    return 0;
}

void QuicSession::updateKeepAliveLocked() {
    if (!conn_) {
        return;
    }
#ifdef DEBUG
    if (is_server_ && quic_server_keep_alive_disabled_for_test()) {
        ASYNC_IO_TRACE("QuicSession::updateKeepAlive TEST_SERVER_DISABLED session=%lld\n",
            static_cast<long long>(session_id_));
        ngtcp2_conn_set_keep_alive_timeout(conn_, UINT64_MAX);
        keepalive_cooldown_until_ = 0;
        return;
    }
#endif
    const ngtcp2_transport_params* rp = ngtcp2_conn_get_remote_transport_params2(conn_);

    // Compute the EFFECTIVE idle timeout per RFC 9000 §10.1.2:
    //   "Each endpoint advertises a max_idle_timeout, but the effective value
    //    at an endpoint is computed as the minimum of the two advertised
    //    values (or the sole advertised value, if only one endpoint
    //    advertises a non-zero value)."
    // ngtcp2 enforces idle close on each side using the effective value, so
    // PINGs must fire often enough to refresh BOTH sides' timers.  We always
    // advertise local_idle_timeout_ns_, so when peer's value is longer (or
    // absent), our local one wins and that's the figure we must beat.
    //
    // The earlier code used `peer_max_idle / 2` directly — wrong: when the
    // peer advertises a longer idle than we do (e.g., OpenAI/Cloudflare
    // advertises 180s, we advertise 75s), keep-alive would fire at 90s but
    // our own ngtcp2 idle timer expires at 75s, surfacing as a misleading
    // "HTTP3-CONNECTION-CLOSED ... by peer during read".
    const ngtcp2_duration peer_idle = (rp && rp->max_idle_timeout)
        ? rp->max_idle_timeout : UINT64_MAX;
    const ngtcp2_duration effective_idle = std::min<ngtcp2_duration>(
        local_idle_timeout_ns_, peer_idle);
    if (effective_idle == UINT64_MAX) {
        // Neither side advertises an idle timeout (we always advertise
        // local_idle_timeout_ns_, so this is unreachable; guard anyway):
        // keepalive is meaningless.
        ngtcp2_conn_set_keep_alive_timeout(conn_, UINT64_MAX);
        keepalive_cooldown_until_ = 0;
        return;
    }
    const ngtcp2_duration keep_ns =
        (effective_idle > 1) ? (effective_idle / 2) : 1;

    if (hasActiveApplicationStreamsLocked()) {
        // Streams are active — keep both sides' idle timers refreshed by
        // PINGing every effective_idle/2 (curl's cf_ngtcp2_setup_keep_alive,
        // lib/vquic/curl_ngtcp2.c:180-215, with the effective value rather
        // than the peer's only), and the path's UDP flow state by PINGing at
        // least every QORE_QUIC_ACTIVE_STREAM_KEEP_ALIVE_NS: a NAT that forgot
        // the flow after 30 s of silence dropped a response sent later until
        // the PING at 37.5 s re-created it (QuicKeepAlive.h)
        const ngtcp2_duration active_keep_ns = qore_quic_active_stream_keep_alive_ns(effective_idle);
        ASYNC_IO_TRACE("QuicSession::updateKeepAlive ACTIVE session=%lld "
            "peer_max_idle_ns=%llu effective_idle_ns=%llu keep_ns=%llu "
            "streams=%zu body_data=%zu streaming_body_data=%zu input_streams=%zu\n",
            (long long)session_id_,
            (unsigned long long)(rp ? rp->max_idle_timeout : 0),
            (unsigned long long)effective_idle,
            (unsigned long long)active_keep_ns, streams_.size(), body_data_.size(),
            streaming_body_data_.size(), stream_input_streams_.size());
        ngtcp2_conn_set_keep_alive_timeout(conn_, active_keep_ns);
        // Active streams cancel any prior cooldown.
        keepalive_cooldown_until_ = 0;
        return;
    }
    // No active streams.  Prefer to keep PINGing for a short cooldown window
    // so a back-to-back request submitted shortly after the last response
    // does not race the peer's idle-close timer (the common pool-reuse
    // pattern).  Without the cooldown, we'd disable keepalive immediately,
    // and a new request submitted within a few seconds could land on a
    // session the peer has already silently closed.
    const ngtcp2_tstamp now = timestamp();
    if (keepalive_cooldown_until_ && now < keepalive_cooldown_until_) {
        // Still within cooldown — keep keepalive enabled.  PINGs continue
        // firing every effective_idle/2; each fire eventually re-enters
        // handleExpiryLocked which calls back into this method to re-check
        // whether the cooldown has expired.
        ngtcp2_conn_set_keep_alive_timeout(conn_, keep_ns);
        return;
    }
    // Cooldown expired (or never armed) and no streams — disable keepalive.
    // Without this, idle pooled H3 client connections accumulate forever
    // because our keepalive pings keep resetting the peer's idle timer (the
    // curl pattern).
    ngtcp2_conn_set_keep_alive_timeout(conn_, UINT64_MAX);
    keepalive_cooldown_until_ = 0;
}

void QuicSession::armKeepAliveCooldownLocked() {
    if (!conn_) {
        return;
    }
    const ngtcp2_transport_params* rp = ngtcp2_conn_get_remote_transport_params2(conn_);
    if (!rp || !rp->max_idle_timeout) {
        return;
    }
    // 2/3 of peer_max_idle balances two concerns: long enough to bridge
    // typical back-to-back request gaps (a few seconds), short enough that
    // an abandoned pool entry winds down well before the peer gives up on
    // it.  At the default 75s peer max_idle this is 50s of grace.
    ngtcp2_duration cooldown_ns = (rp->max_idle_timeout * 2) / 3;
    if (cooldown_ns < 1) {
        cooldown_ns = 1;
    }
    keepalive_cooldown_until_ = timestamp() + cooldown_ns;
}

int QuicSession::extendMaxLocalStreamsBidiCallback(ngtcp2_conn* /* conn */,
                                                    uint64_t /* max_streams */,
                                                    void* /* user_data */) {
    // Client: can open more request streams
    return 0;
}

int QuicSession::extendMaxRemoteStreamsBidiCallback(ngtcp2_conn* /* conn */,
                                                     uint64_t max_streams,
                                                     void* user_data) {
    // Server: the client is now permitted to open more bidirectional request streams.
    // Keep nghttp3 in sync so PRIORITY_UPDATE frames referencing those new stream IDs
    // are accepted rather than rejected with NGHTTP3_ERR_H3_ID_ERROR.
    auto* session = static_cast<QuicSession*>(user_data);
    if (session->is_server_ && session->h3_conn_) {
        nghttp3_conn_set_max_client_streams_bidi(session->h3_conn_, max_streams);
    }
    return 0;
}

int QuicSession::extendMaxStreamDataCallback(ngtcp2_conn* /* conn */,
                                              int64_t stream_id,
                                              uint64_t max_data,
                                              void* user_data,
                                              void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);

    // Unblock the stream in HTTP/3 layer if it was blocked
    if (session->h3_conn_) {
        nghttp3_conn_unblock_stream(session->h3_conn_, stream_id);
    }

    // Signal that there may be more data to write now that the flow control
    // window has been extended
    session->pending_write_.store(true, std::memory_order_release);

    return 0;
}

int QuicSession::recvTxKeyCallback(ngtcp2_conn* /* conn */,
                                   ngtcp2_encryption_level level,
                                   void* user_data) {
    // Detect 0-RTT TX key installation — when the 0-RTT encryption level key
    // is installed, the client can start sending early data
    auto* session = static_cast<QuicSession*>(user_data);
    if (level == NGTCP2_ENCRYPTION_LEVEL_0RTT && session->attempting_0rtt_.load(std::memory_order_acquire)) {
        session->early_data_ready_.store(true, std::memory_order_release);
        printd(3, "QuicSession::recvTxKeyCallback(): 0-RTT TX key installed (session %lld)\n",
            (long long)session->session_id_);
    }
    // HTTP/3 setup is deferred to the poll loop (QCS_SETUP_HTTP3 state)
    // after the handshake is fully complete and transport parameters are
    // exchanged, so that uni-stream limits are available.
    return 0;
}

int QuicSession::newSessionTicketCallback(SSL* ssl, SSL_SESSION* session) {
    // NOTE: This is called from OpenSSL (C code) — C++ exceptions must NOT propagate.
    // All allocating operations (std::string, std::vector) are wrapped in try/catch.
    try {
        // Get the QuicSession from SSL app_data
        auto* conn_ref = static_cast<ngtcp2_crypto_conn_ref*>(SSL_get_app_data(ssl));
        if (!conn_ref || !conn_ref->user_data) {
            return 0;
        }
        auto* qs = static_cast<QuicSession*>(conn_ref->user_data);

        // Verify the session ticket has max_early_data == 0xffffffff (QUIC requirement)
        // RFC 9001 §4.6.1: "A client MUST treat receipt of a TLS NewSessionTicket
        // message with a max_early_data_size of any value other than 0xffffffff as
        // a connection error of type PROTOCOL_VIOLATION."
        uint32_t max_early_data = SSL_SESSION_get_max_early_data(session);
        if (max_early_data != 0xffffffff) {
            printd(3, "QuicSession::newSessionTicketCallback(): ignoring ticket with "
                "max_early_data=%u (expected 0xffffffff)\n", max_early_data);
            // Return 0: OpenSSL frees the session
            return 0;
        }

        // Encode transport params for 0-RTT restoration
        uint8_t tp_buf[512];
        ngtcp2_ssize tp_len = ngtcp2_conn_encode_0rtt_transport_params(qs->conn_, tp_buf, sizeof(tp_buf));
        if (tp_len < 0) {
            printd(2, "QuicSession::newSessionTicketCallback(): encode_0rtt_transport_params failed: %s\n",
                ngtcp2_strerror(static_cast<int>(tp_len)));
            return 0;
        }

        // Build cached ticket — order: assign vector first (can throw), then up_ref session
        // (can't fail). This avoids leaking a ref count if vector::assign throws.
        QuicCachedTicket ticket;
        ticket.transport_params.assign(tp_buf, tp_buf + tp_len);
        SSL_SESSION_up_ref(session);
        ticket.session = session;

        // Store in cache keyed by origin and trust configuration
        const std::string& origin = qs->ticket_cache_key_;
        QuicSessionTicketCache::instance().store(origin, std::move(ticket));

        printd(3, "QuicSession::newSessionTicketCallback(): cached ticket for '%s' "
            "(tp_len=%zd, session %lld)\n", origin.c_str(), tp_len, (long long)qs->session_id_);
    } catch (const std::exception& e) {
        printd(0, "QuicSession::newSessionTicketCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::newSessionTicketCallback(): unknown exception\n");
    }

    return 0;
}

int QuicSession::earlyDataRejectedCallback(ngtcp2_conn* /* conn */, void* user_data) {
    // NOTE: This is called from ngtcp2 (C code) — C++ exceptions must NOT propagate.
    auto* session = static_cast<QuicSession*>(user_data);
    session->early_data_rejected_.store(true, std::memory_order_release);

    try {
        // Invalidate the cached ticket since the server rejected 0-RTT
        const std::string& origin = session->ticket_cache_key_;
        QuicSessionTicketCache::instance().remove(origin);

        printd(2, "QuicSession::earlyDataRejectedCallback(): 0-RTT rejected by server, "
            "removed cached ticket for '%s' (session %lld)\n",
            origin.c_str(), (long long)session->session_id_);
    } catch (const std::exception& e) {
        printd(0, "QuicSession::earlyDataRejectedCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::earlyDataRejectedCallback(): unknown exception\n");
    }

    return 0;
}

// ===== Path Validation / Migration Callbacks =====
//
// All ngtcp2 callbacks below are invoked from C code (ngtcp2_conn_read_pkt,
// ngtcp2_conn_writev_stream, etc.).  C++ exceptions must NEVER propagate
// through C stack frames — this is undefined behavior.  Every callback wraps
// its body in try/catch(...) to guarantee this invariant.

int QuicSession::pathValidationCallback(ngtcp2_conn* /* conn */,
                                         uint32_t flags,
                                         const ngtcp2_path* path,
                                         const ngtcp2_path* /* old_path */,
                                         ngtcp2_path_validation_result res,
                                         void* user_data) {
    auto* session = static_cast<QuicSession*>(user_data);
    try {
        switch (res) {
            case NGTCP2_PATH_VALIDATION_RESULT_SUCCESS:
                printd(2, "QuicSession::pathValidationCallback(): path validation SUCCESS "
                    "(session %lld)\n", (long long)session->session_id_);
                // Use *Locked variants: this callback is invoked from
                // ngtcp2_conn_read_pkt() inside readPacketLocked() which
                // already holds mtx_.  Avoids recursive lock acquisition.
                session->updateRemoteAddrLocked(
                    reinterpret_cast<const struct sockaddr*>(path->remote.addr),
                    path->remote.addrlen);
                session->updateLocalAddrLocked(
                    reinterpret_cast<const struct sockaddr*>(path->local.addr),
                    path->local.addrlen);
                break;
            case NGTCP2_PATH_VALIDATION_RESULT_FAILURE:
            case NGTCP2_PATH_VALIDATION_RESULT_ABORTED:
                printd(2, "QuicSession::pathValidationCallback(): path validation %s (session %lld)\n",
                    res == NGTCP2_PATH_VALIDATION_RESULT_FAILURE ? "FAILURE" : "ABORTED",
                    (long long)session->session_id_);
                // the path of a client's last migration failed (a validation that a migration aborts is that of a
                // path that it leaves, which the server may have taken a connection ID for): if the client received
                // nothing on it, the server has not answered on it, and the connection ID that the migration counted
                // as taken is not counted any more; if the server took one, it retires it, which removes it (see
                // serverSpareClientCidsLocked(), qore#7847).  A client's path validations are those of its
                // migrations, whose new path ngtcp2 reports here, and that of a migration to the server's preferred
                // address, which no migration of initiateMigration() counted; the validations of ngtcp2 that report
                // nothing (NGTCP2_PV_FLAG_DONT_CARE) do not call this
                if (!session->is_server_ && !session->in_initiate_migration_
                        && !(flags & NGTCP2_PATH_VALIDATION_FLAG_PREFERRED_ADDR)
                        && session->client_migrations_pending_
                        && path->local.addrlen == session->last_migration_local_len_
                        && !memcmp(path->local.addr, &session->last_migration_local_,
                            session->last_migration_local_len_)) {
                    --session->client_migrations_pending_;
                }
                break;
        }
    } catch (const std::exception& e) {
        printd(0, "QuicSession::pathValidationCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::pathValidationCallback(): unknown exception\n");
    }
    return 0;
}

int QuicSession::beginPathValidationCallback(ngtcp2_conn* /* conn */,
                                              uint32_t /* flags */,
                                              const ngtcp2_path* /* path */,
                                              const ngtcp2_path* /* fallback_path */,
                                              void* user_data) {
    try {
        [[maybe_unused]] auto* session = static_cast<QuicSession*>(user_data);
        printd(3, "QuicSession::beginPathValidationCallback(): path validation started "
            "(session %lld)\n", (long long)session->session_id_);
    } catch (const std::exception& e) {
        printd(0, "QuicSession::beginPathValidationCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::beginPathValidationCallback(): unknown exception\n");
    }
    return 0;
}

int QuicSession::removeConnectionIdCallback(ngtcp2_conn* /* conn */,
                                             const ngtcp2_cid* cid,
                                             void* user_data) {
    auto* session = static_cast<QuicSession*>(user_data);
    // Lifecycle guarantee: dispatcher_ is set once during initServer() and cleared
    // only in ~QuicSession() (after ngtcp2_conn_del destroys conn_, which prevents
    // further callbacks).  This callback runs inside ngtcp2_conn_read_pkt() under
    // mtx_, so dispatcher_ is guaranteed non-null for the session's entire active
    // lifetime.  The null check is defensive — the try/catch guards against
    // unregisterConnectionId() throwing if the CID was already removed.
    try {
        if (!session->is_server_) {
            // the server retired it, and ngtcp2 removes it (see serverSpareClientCidsLocked())
            for (auto i = session->client_cids_.begin(), e = session->client_cids_.end(); i != e; ++i) {
                if (i->cid.size() == cid->datalen && !memcmp(i->cid.data(), cid->data, cid->datalen)) {
                    session->client_cids_.erase(i);
                    break;
                }
            }
        }
        if (session->dispatcher_) {
            std::string cid_str(reinterpret_cast<const char*>(cid->data), cid->datalen);
            session->dispatcher_->unregisterConnectionId(cid_str);
            printd(3, "QuicSession::removeConnectionIdCallback(): unregistered retired CID "
                "(session %lld, cid_len=%zu)\n",
                (long long)session->session_id_, cid->datalen);
        }
    } catch (const std::exception& e) {
        printd(0, "QuicSession::removeConnectionIdCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::removeConnectionIdCallback(): unknown exception\n");
    }
    return 0;
}

int QuicSession::dcidStatusCallback(ngtcp2_conn* /* conn */,
                                     ngtcp2_connection_id_status_type type,
                                     uint64_t seq,
                                     const ngtcp2_cid* cid,
                                     const uint8_t* /* token */,
                                     void* user_data) {
    try {
        [[maybe_unused]] auto* session = static_cast<QuicSession*>(user_data);
        [[maybe_unused]] const char* type_str;
        switch (type) {
            case NGTCP2_CONNECTION_ID_STATUS_TYPE_ACTIVATE:
                type_str = "ACTIVATE";
                break;
            case NGTCP2_CONNECTION_ID_STATUS_TYPE_DEACTIVATE:
                type_str = "DEACTIVATE";
                break;
            default:
                type_str = "UNKNOWN";
                break;
        }
        printd(3, "QuicSession::dcidStatusCallback(): DCID %s seq=%" PRIu64 " cid_len=%zu "
            "(session %lld)\n",
            type_str, seq, cid->datalen, (long long)session->session_id_);
    } catch (const std::exception& e) {
        printd(0, "QuicSession::dcidStatusCallback(): exception: %s\n", e.what());
    } catch (...) {
        printd(0, "QuicSession::dcidStatusCallback(): unknown exception\n");
    }
    return 0;
}

// ===== Path Update Methods =====

void QuicSession::updateRemoteAddr(const struct sockaddr* addr, socklen_t len) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    updateRemoteAddrLocked(addr, len);
}

void QuicSession::updateRemoteAddrLocked(const struct sockaddr* addr, socklen_t len) {
    if (len > sizeof(remote_addr_)) {
        printd(0, "QuicSession::updateRemoteAddrLocked(): address too large (%d > %zu), "
            "ignoring (session %lld)\n", (int)len, sizeof(remote_addr_),
            (long long)session_id_);
        return;
    }
    memcpy(&remote_addr_, addr, len);
    remote_addrlen_ = len;
    path_migrated_.store(true, std::memory_order_release);
    migration_gen_.fetch_add(1, std::memory_order_release);
    printd(3, "QuicSession::updateRemoteAddrLocked(): remote address updated (session %lld, gen=%" PRIu64 ")\n",
        (long long)session_id_, migration_gen_.load(std::memory_order_relaxed));
}

void QuicSession::updateLocalAddr(const struct sockaddr* addr, socklen_t len) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    updateLocalAddrLocked(addr, len);
}

void QuicSession::updateLocalAddrLocked(const struct sockaddr* addr, socklen_t len) {
    if (len > sizeof(local_addr_)) {
        printd(0, "QuicSession::updateLocalAddrLocked(): address too large (%d > %zu), "
            "ignoring (session %lld)\n", (int)len, sizeof(local_addr_),
            (long long)session_id_);
        return;
    }
    memcpy(&local_addr_, addr, len);
    local_addrlen_ = len;
    printd(3, "QuicSession::updateLocalAddrLocked(): local address updated (session %lld)\n",
        (long long)session_id_);
}

// ===== Connection Migration =====

int QuicSession::initiateMigration(
    const struct sockaddr* new_local, socklen_t new_local_len,
    const struct sockaddr* new_remote, socklen_t new_remote_len,
    ExceptionSink* xsink, bool* conn_id_blocked) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!conn_) {
        xsink->raiseException("QUIC-MIGRATION-ERROR", "QUIC connection not initialized");
        return -1;
    }
    if (is_server_) {
        xsink->raiseException("QUIC-MIGRATION-ERROR",
            "connection migration can only be initiated by the client");
        return -1;
    }
    if (!handshake_completed_.load(std::memory_order_acquire)) {
        xsink->raiseException("QUIC-MIGRATION-ERROR",
            "cannot migrate before handshake is complete");
        return -1;
    }

    // Validate address family consistency — QUIC does not support cross-family
    // migration (e.g. IPv4 → IPv6); ngtcp2 would reject it, but we provide a
    // clearer error message here
    sa_family_t current_family = remote_addr_.ss_family;
    if (new_remote->sa_family != current_family) {
        xsink->raiseException("QUIC-MIGRATION-ERROR",
            "address family mismatch: connection uses %s but new remote address is %s",
            current_family == AF_INET ? "IPv4" : "IPv6",
            new_remote->sa_family == AF_INET ? "IPv4" : "IPv6");
        return -1;
    }
    if (new_local->sa_family != current_family) {
        xsink->raiseException("QUIC-MIGRATION-ERROR",
            "address family mismatch: connection uses %s but new local address is %s",
            current_family == AF_INET ? "IPv4" : "IPv6",
            new_local->sa_family == AF_INET ? "IPv4" : "IPv6");
        return -1;
    }

    // Build the new path
    ngtcp2_path path = {};
    // NOTE: ngtcp2_conn_initiate_immediate_migration() copies the path addresses,
    // so stack-local storage is safe here
    struct sockaddr_storage local_storage, remote_storage;
    memcpy(&local_storage, new_local, new_local_len);
    memcpy(&remote_storage, new_remote, new_remote_len);
    path.local.addr = reinterpret_cast<ngtcp2_sockaddr*>(&local_storage);
    path.local.addrlen = new_local_len;
    path.remote.addr = reinterpret_cast<ngtcp2_sockaddr*>(&remote_storage);
    path.remote.addrlen = new_remote_len;

    // the server must hold a spare connection ID of the client to answer on the new path (RFC 9000 section 5.1.1,
    // qore#7847)
    if (serverSpareClientCidsLocked() <= 0) {
#ifdef DEBUG
        quic_test_client_spare_cid_blocks.fetch_add(1, std::memory_order_acq_rel);
#endif
        if (conn_id_blocked) {
            *conn_id_blocked = true;
            return 1;
        }
        xsink->raiseException("QUIC-MIGRATION-ERROR", "the server holds no spare connection ID of the client to "
            "answer on a new path; the connection was not migrated");
        return -1;
    }

    // a path validation that ngtcp2 aborts in the call is that of the path that the migration leaves (see
    // pathValidationCallback())
    in_initiate_migration_ = true;
    int rv = ngtcp2_conn_initiate_immediate_migration(conn_, &path, nowLocked());
    in_initiate_migration_ = false;
    if (rv == NGTCP2_ERR_CONN_ID_BLOCKED && conn_id_blocked) {
        // the caller waits for the peer to provide a spare connection ID
        *conn_id_blocked = true;
        return 1;
    }
    if (rv != 0) {
        const char* detail;
        switch (rv) {
            case NGTCP2_ERR_INVALID_STATE:
                detail = "connection not in a migratable state "
                    "(handshake may not be confirmed or connection is closing)";
                break;
            case NGTCP2_ERR_CONN_ID_BLOCKED:
                detail = "no spare connection IDs available for migration "
                    "(active_connection_id_limit exhausted)";
                break;
            case NGTCP2_ERR_INVALID_ARGUMENT:
                detail = "invalid path addresses";
                break;
            default:
                detail = ngtcp2_strerror(rv);
                break;
        }
        xsink->raiseException("QUIC-MIGRATION-ERROR",
            "ngtcp2_conn_initiate_immediate_migration failed: %s (rv=%d)", detail, rv);
        return -1;
    }

    // Exception safety: the ngtcp2 call above is the only fallible operation.
    // If it fails, we return early without modifying any session state.  The
    // operations below are all infallible (memcpy, atomic store/fetch_add on
    // POD types), so there is no partial-update risk.  The entire sequence runs
    // under mtx_ to prevent concurrent readers from seeing inconsistent state.

    // Update stored addresses to the new path
    memcpy(&local_addr_, new_local, new_local_len);
    local_addrlen_ = new_local_len;
    memcpy(&remote_addr_, new_remote, new_remote_len);
    remote_addrlen_ = new_remote_len;

    // Set migration flag and increment generation
    path_migrated_.store(true, std::memory_order_release);
    migration_gen_.fetch_add(1, std::memory_order_release);

    // the server takes a connection ID of the client for the new path (see serverSpareClientCidsLocked())
    ++client_migrations_pending_;
    memcpy(&last_migration_local_, new_local, new_local_len);
    last_migration_local_len_ = new_local_len;
#ifdef DEBUG
    test_dead_path_.store(quic_test_client_dead_next_migration.exchange(false, std::memory_order_acq_rel),
        std::memory_order_release);
#endif

    // Flush PATH_CHALLENGE packets
    pending_write_.store(true, std::memory_order_release);

    printd(2, "QuicSession::initiateMigration(): migration initiated "
        "(session %lld, gen=%" PRIu64 ")\n",
        (long long)session_id_, migration_gen_.load(std::memory_order_relaxed));

    return 0;
}

// ===== nghttp3 Static Callbacks =====

int QuicSession::h3BeginHeadersCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                         void* conn_user_data, void* /* stream_user_data */) {
    try {
        auto* session = static_cast<QuicSession*>(conn_user_data);
        session->getOrCreateStream(stream_id)->header_list_size = 0;
        if (auto oit = session->open_bidi_streams_.find(stream_id); oit != session->open_bidi_streams_.end()) {
            oit->second = true;
        }
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }
    return 0;
}

//! counts a header field against the limit of the header list, and rejects the stream when it is exceeded
/** @return true if the field is not to be kept: the stream is rejected (qore#6867)
*/
bool QuicSession::h3CheckHeaderListSize(QuicSession* session, QuicStreamInfo& stream, int64_t stream_id,
        size_t name_len, size_t value_len) {
    if (stream.header_too_large) {
        return true;
    }
    stream.header_list_size += name_len + value_len + 32;
    size_t max_size = session->max_header_list_size_.load(std::memory_order_relaxed);
    if (stream.header_list_size <= max_size) {
        // only here, so that a header without end does not keep the request alive
        if (stream.http_progress) {
            stream.http_progress->note();
        }
        return false;
    }
    // fail closed: nothing more of the header list is kept; the rest of the header block is decoded and dropped, as
    // nghttp3 cannot be told to stop a header block in the middle (an error returned from a callback ends the whole
    // connection), and the stream ends with an error when the block ends (see h3EndHeadersCallback())
    stream.header_too_large = true;
    stream.headers.clear();
    stream.trailers.clear();
    stream.error_message = "the HTTP/3 header of stream " + std::to_string(stream_id)
        + " exceeds the maximum size of " + std::to_string(max_size) + " bytes";
    return true;
}

int QuicSession::h3RecvHeaderCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                       int32_t /* token */, nghttp3_rcbuf* name,
                                       nghttp3_rcbuf* value, uint8_t /* flags */,
                                       void* conn_user_data, void* /* stream_user_data */) {
    try {
        auto* session = static_cast<QuicSession*>(conn_user_data);
        auto* stream = session->getOrCreateStream(stream_id);

        nghttp3_vec name_vec = nghttp3_rcbuf_get_buf(name);
        nghttp3_vec value_vec = nghttp3_rcbuf_get_buf(value);

        if (h3CheckHeaderListSize(session, *stream, stream_id, name_vec.len, value_vec.len)) {
            return 0;
        }

        std::string name_str(reinterpret_cast<const char*>(name_vec.base), name_vec.len);
        std::string value_str(reinterpret_cast<const char*>(value_vec.base), value_vec.len);

        // Handle pseudo-headers
        if (name_str == ":status") {
            char* end = nullptr;
            long val = strtol(value_str.c_str(), &end, 10);
            if (end == value_str.c_str() || *end != '\0' || val < 100 || val >= 600) {
                return NGHTTP3_ERR_MALFORMED_HTTP_HEADER;
            }
            stream->status_code = static_cast<int>(val);
        } else if (name_str == ":method") {
            stream->method = value_str;
            // RFC 9220: Detect CONNECT request (may already have :protocol)
            if (value_str == "CONNECT" && !stream->connect_protocol.empty()) {
                stream->is_connect = true;
                stream->connect_tunnel_active = true;
            }
        } else if (name_str == ":path") {
            stream->path = value_str;
        } else if (name_str == ":authority") {
            stream->authority = value_str;
        } else if (name_str == ":scheme") {
            stream->scheme = value_str;
        } else if (name_str == ":protocol") {
            // RFC 9220: :protocol pseudo-header for extended CONNECT
            stream->connect_protocol = value_str;
            if (stream->method == "CONNECT") {
                stream->is_connect = true;
                stream->connect_tunnel_active = true;
            }
        } else {
            stream->headers[name_str].push_back(value_str);
        }
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }

    return 0;
}

int QuicSession::h3RecvTrailerCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                       int32_t /* token */, nghttp3_rcbuf* name,
                                       nghttp3_rcbuf* value, uint8_t /* flags */,
                                       void* conn_user_data, void* /* stream_user_data */) {
    try {
        auto* session = static_cast<QuicSession*>(conn_user_data);
        auto* stream = session->getOrCreateStream(stream_id);

        nghttp3_vec name_vec = nghttp3_rcbuf_get_buf(name);
        nghttp3_vec value_vec = nghttp3_rcbuf_get_buf(value);

        if (h3CheckHeaderListSize(session, *stream, stream_id, name_vec.len, value_vec.len)) {
            return 0;
        }

        std::string name_str(reinterpret_cast<const char*>(name_vec.base), name_vec.len);
        // trailers carry no pseudo-header fields (RFC 9114 section 4.1)
        if (!name_str.empty() && name_str[0] != ':') {
            stream->trailers[name_str].emplace_back(reinterpret_cast<const char*>(value_vec.base), value_vec.len);
        }
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }

    return 0;
}

int QuicSession::h3EndHeadersCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                       int fin, void* conn_user_data,
                                       void* /* stream_user_data */) {
    try {
        auto* session = static_cast<QuicSession*>(conn_user_data);
        auto* stream = session->getOrCreateStream(stream_id);
        // an interim response (RFC 9110 section 15.2) is not the response to the request: it is reported to the event
        // sink only, and the client waits for the final response, whose header nghttp3 delivers as another header
        // block; if FIN comes with the interim response, nghttp3 closes the connection for the malformed message
        // (qore#9803)
        if (!session->is_server_ && !stream->header_too_large && !stream->too_many_interim_responses
                && qore_http_is_interim_status(stream->status_code)) {
            session->recordResponseHeaderEvent(*stream);
            // nothing of an interim response applies to the final one
            stream->headers.clear();
            stream->status_code = 0;
            if (++stream->interim_response_count <= QORE_HTTP_MAX_INTERIM_RESPONSES) {
                return 0;
            }
            stream->too_many_interim_responses = true;
            stream->error_message = "the server sent more than the maximum of "
                + std::to_string(QORE_HTTP_MAX_INTERIM_RESPONSES) + " interim (1xx) responses on HTTP/3 stream "
                + std::to_string(stream_id) + " without sending a final response";
        }
        if (stream->header_too_large || stream->too_many_interim_responses) {
            // the header list was larger than the limit and was dropped (see h3CheckHeaderListSize()), or no final
            // response came: the stream is reset, so that the request is not dispatched; a client's request ends with
            // the error (qore#6867)
            nghttp3_conn_shutdown_stream_read(session->h3_conn_, stream_id);
            int rv = session->is_server_
                ? ngtcp2_conn_shutdown_stream(session->conn_, 0, stream_id, NGHTTP3_H3_EXCESSIVE_LOAD)
                : ngtcp2_conn_shutdown_stream_read(session->conn_, 0, stream_id, NGHTTP3_H3_EXCESSIVE_LOAD);
            if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
                printd(1, "h3EndHeadersCallback(): shutting down stream %lld failed: %s\n", (long long)stream_id,
                    ngtcp2_strerror(rv));
            }
            if (!session->is_server_) {
                // the error ends a tunnel that waits for its response: takeCompletedStream() gives no error for a
                // tunnel that is still active
                stream->connect_tunnel_active = false;
                session->markStreamComplete(stream_id);
            }
            return 0;
        }
        stream->headers_complete = true;
        stream->headers_end_stream = (fin != 0);
        if (!session->is_server_ && stream->status_code >= 200) {
            stream->client_recv_header_bytes = HttpClientEventSink::estimateHttpHeaderMapBytes(stream->headers);
        }
        // record the response header for the event sink of the client that issued the request: the
        // stream is erased from the session as soon as its response completes, which can happen before
        // the caller's poll operation runs again
        session->recordResponseHeaderEvent(*stream);

        // Pre-allocate body buffer using content-length hint to avoid repeated
        // reallocation in h3RecvDataCallback
        if (!fin) {
            auto cl_it = stream->headers.find("content-length");
            if (cl_it != stream->headers.end() && !cl_it->second.empty()) {
                char* end = nullptr;
                long cl = strtol(cl_it->second[0].c_str(), &end, 10);
                // Server: limit pre-alloc to QUIC_MAX_STREAM_BODY (DoS protection)
                // Client: allow larger pre-alloc (up to 64MB) for response bodies
                size_t max_reserve = session->is_server_
                    ? QUIC_MAX_STREAM_BODY : (64 * 1024 * 1024);
                // a client response body is never reserved beyond the maximum response body size
                int64_t max_response = session->max_response_body_size_.load(std::memory_order_relaxed);
                if (!session->is_server_ && max_response > 0 && static_cast<size_t>(max_response) < max_reserve) {
                    max_reserve = static_cast<size_t>(max_response);
                }
                if (cl > 0 && static_cast<size_t>(cl) <= max_reserve) {
                    stream->body.reserve(static_cast<size_t>(cl));
                }
            }
        }

        // RFC 9220: Extended CONNECT streams stay open for bidirectional tunnel
        // (e.g., WebSocket framing) — do NOT mark complete even if fin is set.
        // Push to completed_streams_ for handler dispatch WITHOUT calling
        // markStreamComplete(), which would set body_complete=true and cause
        // isStreamComplete() to return true immediately — preventing the
        // Queue-based drain from buffering tunnel data before the sentinel.
        //
        // Set `dispatched=true` BEFORE pushing to completed_streams_: without
        // this, takeHeadersReadyStreamCopy() (which looks for
        // headers_complete && !dispatched) ALSO picks up this stream in
        // headers-only mode, resulting in two handler_pool.submit() dispatches
        // for the same CONNECT request — a spurious headers-only one that
        // sits for 30 s and then triggers cleanupQuicStream + an unsolicited
        // fin=1 on the tunnel, dropping the WebSocket after the first wave
        // of traffic.
        // a request without a body that a fast route of the listener answers is not dispatched
        if (session->is_server_ && fin && !stream->is_connect && session->serveFastRoute(*stream)) {
            stream->fin_received = true;
            return 0;
        }

        if (stream->is_connect && !stream->connect_protocol.empty()) {
            stream->headers_complete = true;
            session->completed_streams_.push(stream_id);
            session->has_completed_streams_.store(true, std::memory_order_release);
            if (session->is_server_) {
                session->dispatched_requests_.emplace(stream_id, false);
                stream->dispatched = true;
                // Pin session in socket's map — same rationale as takeHeadersReadyStreamCopy
                session->dispatched_stream_count_.fetch_add(1,
                    std::memory_order_release);
                printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD
                    " CONNECT dispatched (body_complete=false, tunnel open)\n", (int64)stream_id);
            } else {
                printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD
                    " client CONNECT headers ready (body_complete=false, tunnel open)\n",
                    (int64)stream_id);
            }
            return 0;
        }

        // a client's streaming response delivers its headers when they arrive, also when no data comes with them
        // (ex: a server that answers an interactive stream with its status and waits for the client), as HTTP/2 does
        // (Http2Session::takeStreamingHeadersReadyCopy()); data that arrives before the event is taken goes with it,
        // and the end of the stream is queued by markStreamComplete() (qore#7285)
        if (!session->is_server_ && !fin && stream->streaming) {
            session->completed_streams_.push(stream_id);
            session->has_completed_streams_.store(true, std::memory_order_release);
            printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD " client streaming response headers "
                "ready\n", (int64)stream_id);
            return 0;
        }

        // In headers-only mode, dispatch immediately on HEADERS
        if (session->headers_only_mode_) {
            if (fin) {
                // FIN on HEADERS = no body; mark truly complete
                printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD " headers-only mode "
                    "FIN on HEADERS - marking complete\n", (int64)stream_id);
                stream->fin_received = true;
                session->markStreamComplete(stream_id);
            } else {
                // No FIN = body expected; stream stays in map with headers_complete=true
                // (set above) so takeHeadersReadyStreamCopy() can find it.
                // body_complete is NOT set — DATA frames are expected.
                printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD " headers-only mode "
                    "no FIN - headers ready for dispatch\n", (int64)stream_id);
            }
            return 0;
        }

        // If fin is set, the stream has no body — mark it complete now
        if (fin) {
            printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD " FIN set - marking complete (body=%d)\n",
                (int64)stream_id, (int)stream->body.size());
            stream->fin_received = true;
            session->markStreamComplete(stream_id);
        } else {
            printd(5, "QuicSession::h3EndHeadersCallback() stream_id=" QLLD " no FIN - waiting for body\n",
                (int64)stream_id);
        }
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }
    return 0;
}

int QuicSession::h3RecvDataCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                     const uint8_t* data, size_t datalen,
                                     void* conn_user_data, void* /* stream_user_data */) {
    try {
        auto* session = static_cast<QuicSession*>(conn_user_data);
        ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback ENTER session=%lld stream_id=%lld datalen=%zu\n",
            (long long)session->getSessionId(), (long long)stream_id, datalen);
#ifdef DEBUG
        if (session->is_server_) {
            qore_dbg_quic_body_credit_stats.received.fetch_add(datalen, std::memory_order_relaxed);
        }
#endif
        // Use find() instead of getOrCreateStream() to avoid recreating zombie streams
        // that were already cleaned up by the handler (via cleanupStream())
        auto it = session->streams_.find(stream_id);
        if (it == session->streams_.end()) {
            // Stream was cleaned up — extend flow control so the connection continues,
            // but discard the data
            ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback DISCARD_CLEANED session=%lld stream_id=%lld datalen=%zu\n",
                (long long)session->getSessionId(), (long long)stream_id, datalen);
            printd(5, "h3RecvDataCallback() stream_id=" QLLD " datalen=%d — stream already cleaned up\n",
                (int64)stream_id, (int)datalen);
            ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                  static_cast<uint64_t>(datalen));
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            return 0;
        }
        auto* stream = it->second.get();
        if (datalen && stream->http_progress) {
            stream->http_progress->note();
        }
        printd(5, "h3RecvDataCallback() stream_id=" QLLD " datalen=%d body_total=%d\n",
            (int64)stream_id, (int)datalen, (int)(stream->body.size() + datalen));
        ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback STREAM_STATE session=%lld stream_id=%lld datalen=%zu is_connect=%d is_server=%d dispatched=%d streaming=%d connect_tunnel_active=%d\n",
            (long long)session->getSessionId(), (long long)stream_id, datalen,
            (int)stream->is_connect, (int)session->is_server_,
            (int)stream->dispatched, (int)stream->streaming,
            (int)stream->connect_tunnel_active);

        // RFC 9220: Extended CONNECT tunnel — deliver data to handler (server side)
        if (stream->is_connect && session->is_server_) {
            // Snapshot the frame-state registration under the lock; release
            // before calling feedData() because feedData() may invoke the
            // send callback, which re-enters sendStreamData() and takes
            // mtx_.  Holding connect_data_mutex_ across feedData() would
            // cause lock-order inversion against concurrent deregistration.
            // The copy is the last reference if another thread ends the registration meanwhile: it is released once
            // this thread has left mtx_ (qore#9742).
            EndedQuicConsumer used(session->mtx_);
            std::shared_ptr<WebSocketStreamFrameState>& frame_state = used.frame_state;
            bool pushed_to_queue = false;
            bool buffered = false;
            // set when a bounded queue has no room for the data, whose stream credit is then withheld (issue #5877)
            bool withhold_stream_credit = false;
            {
                std::lock_guard<std::mutex> lg(session->connect_data_mutex_);
                auto fit = session->connect_stream_frame_states_.find(stream_id);
                if (fit != session->connect_stream_frame_states_.end()) {
                    frame_state = fit->second;
                } else {
                    auto qit = session->connect_stream_queues_.find(stream_id);
                    if (qit != session->connect_stream_queues_.end()) {
                        // Direct push to registered raw-data Queue
                        SimpleRefHolder<BinaryNode> bin(new BinaryNode());
                        bin->append(data, datalen);
                        withhold_stream_credit = session->pushConnectQueueLocked(qit->second, bin.release(), true)
                            == ConnectQueuePush::Pending;
                        pushed_to_queue = true;
                        ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback CONNECT_SRV_PUSH session=%lld stream_id=%lld datalen=%zu\n",
                            (long long)session->getSessionId(), (long long)stream_id, datalen);
                        printd(5, "h3RecvDataCallback() stream_id=" QLLD
                            " datalen=%d direct-push to Queue\n",
                            (int64)stream_id, (int)datalen);
                    } else {
                        // Fallback: buffer for later (neither frame-state
                        // nor Queue registered yet)
                        session->appendConnectStreamDataLocked(stream_id, data, datalen);
                        buffered = true;
                        ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback CONNECT_SRV_BUFFER session=%lld stream_id=%lld datalen=%zu total_buffered=%zu (no Queue registered)\n",
                            (long long)session->getSessionId(), (long long)stream_id,
                            datalen, session->connect_stream_data_.find(stream_id)->second.size());
                        printd(5, "h3RecvDataCallback() stream_id=" QLLD
                            " datalen=%d buffered (no Queue registered)\n",
                            (int64)stream_id, (int)datalen);
                    }
                }
            }
            // the stream credit of the data of a frame state is granted by its hook as the handler takes the messages,
            // and that of the data buffered before a registration when the registration takes it: the transport takes
            // a stream's data only as fast as the handler takes its messages
            bool defer_stream_credit = frame_state || buffered;
            if (defer_stream_credit) {
                session->deferred_stream_credit_[stream_id] += datalen;
#ifdef DEBUG
                qore_dbg_stream_credit_deferred(datalen);
#endif
            }
            if (frame_state) {
                // the credit that the feed grants (data that makes no message, the advance of a message in progress)
                // is sent by the reader of the packet after it, as the credit extended here at arrival before; also
                // when the server's poll operation, which defers the wake-ups of its cycle, does not read it
                HttpStreamWakeDeferral deferral(&session->connect_queue_wake_hash_, true);
                [[maybe_unused]] int pushed = frame_state->feedData(data, datalen);
#ifdef DEBUG
                if (qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicConnectFrameData)) {
                    // the test has another thread end the registration, whose call cannot return before this step has
                    // ended: wait until that thread has released its reference; the limit is a hang guard only
                    for (int i = 0; i < 6000 && frame_state.use_count() > 1; ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                }
#endif
                ASYNC_IO_TRACE("QuicSession::h3RecvDataCallback CONNECT_SRV_FRAME session=%lld stream_id=%lld datalen=%zu msgs_pushed=%d\n",
                    (long long)session->getSessionId(), (long long)stream_id,
                    datalen, pushed);
                (void)pushed_to_queue;
                (void)buffered;
            }
            // Stream data is dispatched by the I/O controller after this
            // continuePoll cycle completes (via on_exit stream queue check
            // in Http3ServerPollOperation). No explicit wake needed — epoll
            // POLLIN on the UDP socket handles inter-cycle data.

            // Extend flow control: the connection's credit is granted as the data arrives; the stream's is withheld for
            // the data that waits for room in a bounded queue, and granted when the queue takes it (issue #5877), and
            // deferred for the data of a frame state and the data buffered before a registration (above)
            if (!withhold_stream_credit && !defer_stream_credit) {
                ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                      static_cast<uint64_t>(datalen));
            }
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            return 0;
        }

        // Client-side CONNECT tunnel: each DATA chunk is held once, in the stream's body, which the async I/O
        // pipeline delivers (ChannelAction → Channel → readData(), or a frame state), or which
        // readConnectStreamData() takes (the low-level Socket::readQuicConnectStreamData() API) (issue #5821)
        if (stream->is_connect && !session->is_server_) {
            stream->body.insert(stream->body.end(), data, data + datalen);
            // Mark as "completed" for incremental delivery — getOutput() builds
            // the response hash with the accumulated body and resets it.
            session->completed_streams_.push(stream_id);
            session->has_completed_streams_.store(true, std::memory_order_release);
            // the connection credit is granted now; the stream credit when the application consumes the data, if a
            // consume hook reports it (issues #5820 and #5821), otherwise now
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            if (stream->credit_on_consume) {
                session->deferred_stream_credit_[stream_id] += datalen;
#ifdef DEBUG
                qore_dbg_stream_credit_deferred(datalen);
#endif
            } else {
                ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                      static_cast<uint64_t>(datalen));
            }
            session->notifyStreamData();
            return 0;
        }

        // For dispatched streams (headers-only mode), buffer data and notify handler.
        // Flow control is NOT extended here — it's extended in takeStreamData() when
        // the handler actually consumes data (consumption-driven flow control). This
        // naturally caps the buffer to the initial flow control window
        // (QUIC_SERVER_INITIAL_MAX_STREAM_DATA = 256KB) and provides backpressure
        // when the handler is slow.  The credit of data that is never read is given when the stream is removed
        // (settleStreamCreditLocked(), issue #9822).
        if (stream->dispatched) {
            stream->body.insert(stream->body.end(), data, data + datalen);
            stream->uncredited.add(datalen);
            if (stream->conn_credit_on_arrival) {
                session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            }
            session->notifyStreamData();
            return 0;
        }

        // Client-side streaming responses (SSE, etc.): incremental delivery
        // to ChannelAction via completed_streams_ — same pattern as CONNECT
        // tunnel (lines above).  Each DATA chunk is accumulated in body, then
        // the stream is pushed to completed_streams_.  takeCompletedStream()
        // moves the body and clears the original, keeping the stream in the
        // map for the next chunk.
        if (stream->streaming && !session->is_server_) {
            stream->body.insert(stream->body.end(), data, data + datalen);
            stream->client_recv_body_bytes += static_cast<int64_t>(datalen);
            session->completed_streams_.push(stream_id);
            session->has_completed_streams_.store(true, std::memory_order_release);
            // the connection credit is granted now; the stream credit when the application consumes the data, if a
            // consume hook reports it (issue #5820), otherwise now
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            if (stream->credit_on_consume) {
                session->deferred_stream_credit_[stream_id] += datalen;
#ifdef DEBUG
                qore_dbg_stream_credit_deferred(datalen);
#endif
            } else {
                ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                      static_cast<uint64_t>(datalen));
            }
            session->notifyStreamData();
            return 0;
        }

        // Guard against unbounded body accumulation — server side only.
        // Uses max_request_body_size_ (set via setMaxRequestBodySize(), propagated
        // from HttpServer's max_request_body_size option).  0 = unlimited.
        // Consistent with Http2Session::onDataChunkRecvCallback().
        if (session->is_server_ && stream->body_too_large) {
            // the rest of an oversized body is discarded; see below
            ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                  static_cast<uint64_t>(datalen));
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            return 0;
        }
        if (session->is_server_ && session->max_request_body_size_ > 0
                && (int64_t)(stream->body.size() + datalen) > session->max_request_body_size_) {
            printd(1, "h3RecvDataCallback: body too large (%zu + %zu > " QLLD ") stream %lld\n",
                stream->body.size(), datalen, (int64)session->max_request_body_size_,
                (long long)stream_id);
            // The buffered bytes and this chunk are kept, so the request is answered with 413 instead of being
            // dispatched with a truncated body, and a reader of the stream's data gets HTTP-BODY-TOO-LARGE after
            // them instead of the end of the body
            stream->body.insert(stream->body.end(), data, data + datalen);
            stream->body_too_large = true;
            stream->error_message = "request body exceeded maximum size ("
                + std::to_string(session->max_request_body_size_) + " bytes)";
            // Notify nghttp3 before ngtcp2 so both layers stay in sync
            nghttp3_conn_shutdown_stream_read(session->h3_conn_, stream_id);
            // Stop reading just this stream, not the whole connection; the server answers the request, so the
            // client is asked to stop sending without error (RFC 9114 section 4.1.2)
            int rv = ngtcp2_conn_shutdown_stream_read(session->conn_, 0, stream_id,
                NGHTTP3_H3_NO_ERROR);
            // Stream may already be closed during shutdown
            if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
                return NGHTTP3_ERR_CALLBACK_FAILURE;
            }
            // Extend offsets so the connection can continue
            ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                  static_cast<uint64_t>(datalen));
            session->creditConnectionLocked(datalen, BodyCredit::Arrival);
            // Mark stream complete with error so callers don't spin until timeout
            session->markStreamComplete(stream_id);
            return 0;
        }
        // a client response body that is returned whole is limited by the client's maximum response body size
        if (!session->is_server_) {
            int64_t max_size = session->max_response_body_size_.load(std::memory_order_relaxed);
            if (max_size > 0 && (int64_t)(stream->body.size() + datalen) > max_size) {
                printd(1, "h3RecvDataCallback: response body too large (%zu + %zu > %lld) stream %lld\n",
                    stream->body.size(), datalen, (long long)max_size, (long long)stream_id);
                std::vector<char>().swap(stream->body);
                stream->body_too_large = true;
                stream->error_message = "the HTTP/3 response body of stream " + std::to_string(stream_id)
                    + " exceeds the maximum response body size of " + std::to_string(max_size) + " bytes";
                // stop reading the stream; nghttp3 before ngtcp2 so both layers stay in sync
                nghttp3_conn_shutdown_stream_read(session->h3_conn_, stream_id);
                int rv = ngtcp2_conn_shutdown_stream_read(session->conn_, 0, stream_id,
                    NGHTTP3_H3_REQUEST_CANCELLED);
                if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
                    return NGHTTP3_ERR_CALLBACK_FAILURE;
                }
                ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                                      static_cast<uint64_t>(datalen));
                session->creditConnectionLocked(datalen, BodyCredit::Arrival);
                session->markStreamComplete(stream_id);
                return 0;
            }
        }
        stream->body.insert(stream->body.end(), data, data + datalen);
        if (!session->is_server_ && !stream->is_connect) {
            stream->client_recv_body_bytes += static_cast<int64_t>(datalen);
        }

        // Extend flow control for DATA payload bytes.
        // nghttp3_conn_read_stream2() intentionally excludes DATA payload from its
        // return value (see nghttp3 docs: "It does not include the amount of data
        // carried by DATA frame which contains application data").  The recv_data
        // callback is responsible for extending flow control by datalen.
        ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                              static_cast<uint64_t>(datalen));
        session->creditConnectionLocked(datalen, BodyCredit::Arrival);
        if (!session->is_server_) {
            session->notifyStreamData();
        }
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }

    return 0;
}

int QuicSession::h3EndStreamCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                      void* conn_user_data, void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    // the end of a WebSocket frame state grants stream credit with the session's lock held: its wake-up is deferred,
    // as in h3RecvDataCallback()
    HttpStreamWakeDeferral wake_deferral(&session->connect_queue_wake_hash_, true);

    try {
        // For CONNECT tunnel streams, set body_complete directly.  Server-side
        // CONNECT request bodies are consumed through the registered connect
        // Queue, while client-side CONNECT responses are delivered through the
        // normal completed_streams_ path so ChannelAction/readData() sees the
        // terminal end_stream event.
        auto it = session->streams_.find(stream_id);
        if (it != session->streams_.end() && !session->is_server_ && !it->second->trailers.empty()) {
            it->second->client_recv_header_bytes +=
                HttpClientEventSink::estimateHttpHeaderMapBytes(it->second->trailers);
        }
        if (it != session->streams_.end() && it->second->is_connect) {
            it->second->state = QuicStreamState::Closed;
            it->second->body_complete = true;
            if (!session->is_server_) {
                // the peer ended the tunnel with its FIN: a reset that follows leaves it ended (see
                // streamCloseCallback())
                it->second->fin_received = true;
                // This is the terminal response event.  Clear the long-lived
                // tunnel flags before queueing so takeCompletedStream() moves
                // and erases the stream instead of keeping a closed client
                // stream in the session map.
                it->second->connect_tunnel_active = false;
                it->second->streaming = false;
                session->completed_streams_.push(stream_id);
                session->has_completed_streams_.store(true,
                    std::memory_order_release);
                session->notifyStreamData();
            }
            // Push NOTHING sentinel to registered Queue (if any) and release reference
            {
                // released after the lock
                EndedQuicConsumer ended(session->mtx_);
                std::lock_guard<std::mutex> lg(session->connect_data_mutex_);
                auto qit = session->connect_stream_queues_.find(stream_id);
                if (qit != session->connect_stream_queues_.end()) {
                    // the data that waits for room is pushed first, then the end (issue #5877)
                    session->endConnectQueueLocked(qit->second, ended);
                    session->connect_stream_queues_.erase(qit);
                    printd(5, "QuicSession::h3EndStreamCallback() stream_id=" QLLD
                        " CONNECT tunnel END_STREAM — sentinel pushed to Queue\n",
                        (int64)stream_id);
                } else {
                    // Also handle frame-state registration symmetrically
                    auto fit = session->connect_stream_frame_states_.find(stream_id);
                    if (fit != session->connect_stream_frame_states_.end()) {
                        // if decoding waits for the handler, the frames that wait are decoded as it takes messages
                        // and the end follows them: the registration stays until then
                        // (resumeConnectStreamFrameStates())
                        if (fit->second->pushCloseSentinel(true)) {
                            ended.frame_state = std::move(fit->second);
                            session->connect_stream_frame_states_.erase(fit);
                            printd(5, "QuicSession::h3EndStreamCallback() stream_id=" QLLD
                                " CONNECT tunnel END_STREAM — sentinel pushed to frame_state queue\n",
                                (int64)stream_id);
                        } else {
                            printd(5, "QuicSession::h3EndStreamCallback() stream_id=" QLLD
                                " CONNECT tunnel END_STREAM — the end follows the frames that wait\n",
                                (int64)stream_id);
                        }
                    } else {
                        printd(5, "QuicSession::h3EndStreamCallback() stream_id=" QLLD
                            " CONNECT tunnel END_STREAM — no Queue registered\n", (int64)stream_id);
                    }
                }
            }
            return 0;
        }

        if (it != session->streams_.end()) {
            it->second->fin_received = true;
        }
        session->markStreamComplete(stream_id);
    } catch (...) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }
    return 0;
}

int QuicSession::h3DeferredConsumeCallback(nghttp3_conn* conn, int64_t stream_id,
                                            size_t consumed, void* conn_user_data,
                                            void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    ASYNC_IO_TRACE("QuicSession::h3DeferredConsumeCallback session=%lld stream_id=%lld consumed=%zu\n",
        (long long)session->getSessionId(), (long long)stream_id, consumed);
    ngtcp2_conn_extend_max_stream_offset(session->conn_, stream_id,
                                          static_cast<uint64_t>(consumed));
    ngtcp2_conn_extend_max_offset(session->conn_, static_cast<uint64_t>(consumed));
    return 0;
}

void QuicSession::recordPeerStreamReset(int64_t stream_id, uint64_t app_error_code) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // a reset of a tunnel that this side ended answers that: the tunnel has ended for the application, and a report
    // would leave a record of a stream whose registrations are released
    if (auto ct = cancelled_server_tunnels_.find(stream_id); ct != cancelled_server_tunnels_.end()) {
        // the server can still send on a tunnel that it only stopped reading (resetStream()), until the client answers:
        // its RESET_STREAM has the code of the STOP_SENDING, and the sends after that report the reset.  The record
        // goes when the stream closes if the tunnel was released before (released_open_streams_), and when the dispatch
        // returns otherwise (releaseStream())
        if (!ct->second.cancelled) {
            peer_reset_streams_[stream_id] = app_error_code;
        }
        return;
    }
    // Mark the stream so subsequent sendStreamData() raises a typed
    // QUIC-STREAM-RESET exception instead of silently appending to a buffer
    // that nghttp3 will discard.  Without this, a tight producer loop on
    // top of DataStream-v1 keeps pushing rows after the server has closed
    // the stream and never observes the failure.
    auto it = streams_.find(stream_id);
    // a reset without an error that answers the server's STOP_SENDING ends the client's half as the server asked:
    // the stream was not abandoned, so it is not reported (its persistent session is not closed for it, qore#7786)
    bool answers_stop_sending = is_server_ && app_error_code == NGHTTP3_H3_NO_ERROR
        && stop_sending_streams_.count(stream_id);
    // it closes only the client's sending side, which the server stopped reading: the server's response on the
    // stream goes on (RFC 9114 section 4.1.2), so its sends are not refused either; they were, which failed a
    // streaming response (Server-Sent Events, for example) to a request whose handler returned before the client
    // ended the request, as soon as the client answered the STOP_SENDING that the end of the handler sent (issue
    // #8113)
    if (answers_stop_sending) {
        return;
    }
    if (it != streams_.end()) {
        it->second->peer_stop_sending = true;
        it->second->peer_close_error_code = app_error_code;
        it->second->state = QuicStreamState::Closed;
        it->second->peer_reset_reported = true;
    }
    // Report the abort exactly once: RESET_STREAM and STOP_SENDING routinely
    // arrive together for the same stream, and nghttp3 then asks us to mirror
    // them, so up to four callbacks can fire for one abandoned stream.
    // only a server's poll operation drains the reports; a STOP_SENDING without an error was not reported
    if (is_server_ && !answers_stop_sending) {
        auto pit = peer_reset_streams_.find(stream_id);
        if (pit == peer_reset_streams_.end() || pit->second == NGHTTP3_H3_NO_ERROR) {
            pending_peer_reset_reports_.push_back(stream_id);
        }
    }
    // Also record the reset in a standalone map so sendStreamData() can still
    // raise QUIC-STREAM-RESET after streamCloseCallback() has erased the stream
    // from streams_.
    peer_reset_streams_[stream_id] = app_error_code;
    if (!is_server_) {
        notifyStreamData();
    }
#ifdef DEBUG
    // dbg_quic_wait_session() (qore#9740)
    qore_dbg_quic_notify_idle_waiters();
#endif
}

int QuicSession::streamOpenCallback(ngtcp2_conn* /* conn */, int64_t stream_id, void* user_data) {
    auto* session = static_cast<QuicSession*>(user_data);
    std::lock_guard<QuicSessionMutex> lock(session->mtx_);
    session->noteBidiStreamOpenLocked(stream_id);
    return 0;
}

int QuicSession::recvStopSendingCallback(ngtcp2_conn* /* conn */, int64_t stream_id, uint64_t app_error_code,
        void* user_data, void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);
    ASYNC_IO_TRACE("QuicSession::recvStopSendingCallback session=%lld stream_id=%lld app_error=%llu\n",
        static_cast<long long>(session->getSessionId()), static_cast<long long>(stream_id),
        static_cast<unsigned long long>(app_error_code));
    // the peer stopped reading the stream: it received the request (see setPeerResponseTimeout())
    if (!session->is_server_) {
        session->endPeerResponseWaitLocked(stream_id);
    }
    session->recordPeerStopSending(stream_id, app_error_code);
    return 0;
}

void QuicSession::recordPeerStopSending(int64_t stream_id, uint64_t app_error_code) {
    if (app_error_code != NGHTTP3_H3_NO_ERROR) {
        recordPeerStreamReset(stream_id, app_error_code);
        return;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = streams_.find(stream_id);
    if (it != streams_.end()) {
        // closed for sending without an error; the receive side and the response on it are not affected
        it->second->peer_stop_sending = true;
    }
    // kept beyond the stream's entry, which is erased once its response is complete, so that a send still reports
    // the closed stream; a reset with an error that was recorded already is kept as it is
    if (peer_reset_streams_.find(stream_id) == peer_reset_streams_.end()) {
        peer_reset_streams_[stream_id] = NGHTTP3_H3_NO_ERROR;
    }
}

int QuicSession::streamResetCallback(ngtcp2_conn* /* conn */, int64_t stream_id,
                                      uint64_t /* final_size */, uint64_t app_error_code,
                                      void* user_data, void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(user_data);
    ASYNC_IO_TRACE("QuicSession::streamResetCallback session=%lld stream_id=%lld app_error=%llu\n",
        (long long)session->getSessionId(), (long long)stream_id,
        (unsigned long long)app_error_code);
    // the peer reset the response: it received the request (see setPeerResponseTimeout())
    if (!session->is_server_) {
        session->endPeerResponseWaitLocked(stream_id);
    }
    // the peer's sending side is reset, also with H3_NO_ERROR, which ends a response before its FIN with an error
    // (see streamCloseCallback(); issue #8105)
    // a client whose own side of the stream is still open (an extended CONNECT tunnel, or a request whose body is
    // streamed) resets its side too, as RFC 9114 section 4.1.1 asks of an endpoint that cancels a request: its data
    // and FIN after the reset are not sent (sendStreamData()), and ngtcp2 closes a stream only when both directions
    // are closed, so the stream stayed open until it was cancelled or the connection failed, and a reader of a
    // response reset before its FIN was never told (issue #8113); the stream now closes (streamCloseCallback()),
    // which ends it for its reader with the reset and releases its records
    bool reset_send = false;
    {
        std::lock_guard<QuicSessionMutex> lock(session->mtx_);
        auto it = session->streams_.find(stream_id);
        if (it != session->streams_.end()) {
            it->second->peer_reset_received = true;
            it->second->peer_reset_error_code = app_error_code;
            // a thread that reads the body of the request is told now: the stream closes only once the client has
            // acknowledged this side's reset, which it does not do if it closes the connection next (issue #9817);
            // the readers of a client are woken in recordPeerStreamReset()
            if (session->is_server_) {
#ifdef DEBUG
                // counted for dbg_quic_read_ends(), which only a debug build has, before a reader can see its end
                qore_dbg_quic_read_ends_reset.fetch_add(1, std::memory_order_relaxed);
#endif
                session->notifyStreamData();
            }
        }
        // a request stream of this client (a client-initiated bidirectional stream, RFC 9000 section 2.1); its entry
        // can be gone already, as that of a streaming response whose end was delivered: its side is reset then too,
        // which ngtcp2 skips when everything sent on it, its FIN included, has been acknowledged
        if (!session->is_server_ && (stream_id & 0x03) == 0) {
            reset_send = it == session->streams_.end() || !it->second->fin_written;
        }
    }
    // RFC 9114 §4.1.2: a reset QUIC stream abandons the HTTP/3 message on it.
    // Tell nghttp3 so it releases its stream state instead of waiting for data
    // that will never arrive.
    if (session->h3_conn_) {
        int rv = nghttp3_conn_shutdown_stream_read(session->h3_conn_, stream_id);
        if (rv != 0 && rv != NGHTTP3_ERR_STREAM_NOT_FOUND) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
    }
    session->recordPeerStreamReset(stream_id, app_error_code);
    if (reset_send) {
        // the peer's error code is sent back, as ngtcp2 does when it answers a STOP_SENDING, and as RFC 9114 section
        // 4.1.1 allows for H3_REQUEST_REJECTED; nghttp3 is told first, so that it produces no more data for the stream.
        // This callback runs on the I/O thread in ngtcp2_conn_read_pkt(), with mtx_ held (readPacketLocked(),
        // readPacketBatch()), which protects both connection objects; the stream is not closed here, but when the
        // peer acknowledges the RESET_STREAM frame
        assert(session->conn_);
        if (session->h3_conn_) {
            nghttp3_conn_shutdown_stream_write(session->h3_conn_, stream_id);
        }
        // a stream that ngtcp2 does not know is skipped (0); an error is NGTCP2_ERR_NOMEM, or
        // NGTCP2_ERR_INVALID_ARGUMENT, which a client-initiated bidirectional stream cannot cause
        int rv = ngtcp2_conn_shutdown_stream_write(session->conn_, 0, stream_id, app_error_code);
        if (rv != 0) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
        // the RESET_STREAM frame is sent by the I/O thread
        session->pending_write_.store(true, std::memory_order_release);
    }
    return 0;
}

int QuicSession::h3StopSendingCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                        uint64_t app_error_code,
                                        void* conn_user_data,
                                        void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    ASYNC_IO_TRACE("QuicSession::h3StopSendingCallback session=%lld stream_id=%lld app_error=%llu\n",
        (long long)session->getSessionId(), (long long)stream_id,
        (unsigned long long)app_error_code);
    session->recordPeerStreamReset(stream_id, app_error_code);
    int rv = ngtcp2_conn_shutdown_stream_read(session->conn_, 0, stream_id, app_error_code);
    // During shutdown, ngtcp2 may have already closed the stream
    if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }
    return 0;
}

int QuicSession::h3ResetStreamCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                        uint64_t app_error_code,
                                        void* conn_user_data,
                                        void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    ASYNC_IO_TRACE("QuicSession::h3ResetStreamCallback session=%lld stream_id=%lld app_error=%llu\n",
        (long long)session->getSessionId(), (long long)stream_id,
        (unsigned long long)app_error_code);
    // RESET_STREAM is the peer's send-side close.  A peer that resets its
    // own send side after replying with an error response also expects us
    // to stop sending (the request stream is symmetrical from the peer's
    // perspective).
    session->recordPeerStreamReset(stream_id, app_error_code);
    int rv = ngtcp2_conn_shutdown_stream_write(session->conn_, 0, stream_id, app_error_code);
    // During shutdown, ngtcp2 may have already closed the stream
    if (rv != 0 && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
        return NGHTTP3_ERR_CALLBACK_FAILURE;
    }
    return 0;
}

#ifdef DEBUG
namespace {
//! the sessions whose staged data dbg_quic_hold_stream_data() held back since the last release
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_quic_held_sessions_m_storage;
std::mutex& dbg_quic_held_sessions_m = dbg_quic_held_sessions_m_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::vector<std::weak_ptr<QuicSession>>> dbg_quic_held_sessions_storage;
std::vector<std::weak_ptr<QuicSession>>& dbg_quic_held_sessions = dbg_quic_held_sessions_storage.value;

//! called from nghttp3's C callback: no exception may leave it
void dbg_quic_note_held_session(QuicSession* session) {
    try {
        std::weak_ptr<QuicSession> w = session->weak_from_this();
        if (w.expired()) {
            return;
        }
        std::lock_guard<std::mutex> lg(dbg_quic_held_sessions_m);
        for (const auto& i : dbg_quic_held_sessions) {
            if (!i.owner_before(w) && !w.owner_before(i)) {
                return;
            }
        }
        dbg_quic_held_sessions.push_back(std::move(w));
    } catch (...) {
        printd(0, "dbg_quic_note_held_session(): the held session could not be recorded\n");
    }
}
}

void QuicSession::dbgResumeHeldStreams() {
    std::vector<std::weak_ptr<QuicSession>> sessions;
    {
        std::lock_guard<std::mutex> lg(dbg_quic_held_sessions_m);
        sessions.swap(dbg_quic_held_sessions);
    }
    for (auto& w : sessions) {
        std::shared_ptr<QuicSession> session = w.lock();
        if (!session) {
            continue;
        }
        std::lock_guard<QuicSessionMutex> lock(session->mtx_);
        if (!session->h3_conn_) {
            continue;
        }
        for (auto& [stream_id, sbd] : session->streaming_body_data_) {
            if (sbd.deferred) {
                int rv = nghttp3_conn_resume_stream(session->h3_conn_, stream_id);
                if (!rv) {
                    sbd.deferred = false;
                    // as sendStreamData(): the session's next write cycle writes the stream's data
                    session->pending_write_.store(true, std::memory_order_release);
                }
            }
        }
        // the buffered bodies that were held (qore#7653)
        for (auto& [stream_id, bd] : session->body_data_) {
            if (bd.offset < bd.data.size() && !nghttp3_conn_resume_stream(session->h3_conn_, stream_id)) {
                session->pending_write_.store(true, std::memory_order_release);
            }
        }
    }
}
#endif

#ifdef DEBUG
int64_t QuicSession::dbgNsUntilExpiry() {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return INT64_MAX;
    }
    ngtcp2_tstamp expiry = ngtcp2_conn_get_expiry(conn_);
    if (expiry == UINT64_MAX) {
        return INT64_MAX;
    }
    ngtcp2_tstamp now = timestamp();
    return expiry > now ? static_cast<int64_t>(std::min<ngtcp2_tstamp>(expiry - now, INT64_MAX)) : 0;
}

int64_t QuicSession::dbgStreamBodyWritten(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto i = streaming_body_data_.find(stream_id);
    return i == streaming_body_data_.end() ? -1 : static_cast<int64_t>(i->second.written);
}
#endif

void QuicSession::noteLengthErrorLocked(int64_t stream_id, QuicStreamingBodyData& sbd, uint64_t len) {
    if (sbd.length_error) {
        return;
    }
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: the streamed response on stream %lld of session %lld has %s "
        "content (%llu bytes) than its content-length (%lld); the stream is reset", (long long)stream_id,
        (long long)session_id_, len > static_cast<uint64_t>(sbd.content_length) ? "more" : "less",
        (unsigned long long)len, (long long)sbd.content_length);
    sbd.length_error = true;
    sbd.deferred = true;
    sbd.data.clear();
    sbd.pending_pong.clear();
    // called from nghttp3's C callback: no exception may leave it; without memory for the record, the stream sends
    // nothing more and is not reset, which the client sees as a stalled stream, not a malformed one
    try {
        pending_length_resets_.push_back(stream_id);
    } catch (const std::bad_alloc&) {
        printd(0, "QuicSession::noteLengthErrorLocked() stream %lld: no memory to record the reset\n",
            (long long)stream_id);
        return;
    }
    pending_write_.store(true, std::memory_order_release);
}

void QuicSession::applyLengthResetsLocked() {
    std::vector<int64_t> ids;
    ids.swap(pending_length_resets_);
    for (int64_t id : ids) {
        // the response is not ended with FIN, which would make it malformed: RESET_STREAM ends it with an error of
        // the stream, which the client handles without closing the connection (RFC 9114 section 4.1.1)
        if (h3_conn_) {
            nghttp3_conn_shutdown_stream_write(h3_conn_, id);
        }
        if (conn_) {
            int rv = ngtcp2_conn_shutdown_stream_write(conn_, 0, id, NGHTTP3_H3_INTERNAL_ERROR);
            if (rv && rv != NGTCP2_ERR_STREAM_NOT_FOUND) {
                printd(1, "QuicSession::applyLengthResetsLocked() stream %lld: %s\n", (long long)id,
                    ngtcp2_strerror(rv));
            }
        }
    }
}

nghttp3_ssize QuicSession::h3ReadDataCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                               nghttp3_vec* vec, size_t veccnt,
                                               uint32_t* pflags,
                                               void* conn_user_data,
                                               void* /* stream_user_data */) {
    auto* session = static_cast<QuicSession*>(conn_user_data);

    // Check non-streaming body data first
    auto it = session->body_data_.find(stream_id);
    if (it != session->body_data_.end()) {
        if (it->second.offset >= it->second.data.size()) {
            *pflags = NGHTTP3_DATA_FLAG_EOF;
            return 0;
        }
#ifdef DEBUG
        // tests hold a buffered body back as a streamed one (qore#7653); the release resumes the stream
        if (qore_dbg_quic_stream_data_held(session->getSessionId(), stream_id)) {
            dbg_quic_note_held_session(session);
            if (qore_dbg_quic_stream_data_held(session->getSessionId(), stream_id)) {
                return NGHTTP3_ERR_WOULDBLOCK;
            }
        }
#endif

        auto& bd = it->second;
        size_t remaining = bd.data.size() - bd.offset;

        if (veccnt > 0) {
            vec[0].base = const_cast<uint8_t*>(bd.data.data() + bd.offset);
            vec[0].len = remaining;
            bd.offset = bd.data.size();  // all data consumed

            *pflags = NGHTTP3_DATA_FLAG_EOF;
            return 1;
        }

        // veccnt == 0: no vector slots available; signal "call again" without EOF
        *pflags = 0;
        return 0;
    }

    // Check streaming body data
    auto sit = session->streaming_body_data_.find(stream_id);
    if (sit != session->streaming_body_data_.end()) {
        auto& sbd = sit->second;
#ifdef DEBUG
        // tests hold the staged data back, as a client that grants no flow-control credit does; the session is
        // recorded, so that the release resumes the stream (dbgResumeHeldStreams()), and the hold is checked again
        // after it is recorded: a release in between finds the session recorded, or this check sees it released
        if ((!sbd.eof || qore_dbg_quic_stream_end_held())
                && qore_dbg_quic_stream_data_held(session->getSessionId(), stream_id)) {
            dbg_quic_note_held_session(session);
            if (qore_dbg_quic_stream_data_held(session->getSessionId(), stream_id)) {
                sbd.deferred = true;
                return NGHTTP3_ERR_WOULDBLOCK;
            }
        }
#endif
        // a stream reset for its length sends nothing more
        if (sbd.length_error) {
            sbd.deferred = true;
            return NGHTTP3_ERR_WOULDBLOCK;
        }
        // a response without content sends none of the data staged for it (qoretechnologies/qore#7212)
        if (sbd.no_body && !sbd.data.empty()) {
            sbd.data.clear();
            sbd.pending_pong.clear();
        }
        // content beyond the declared length would make the response malformed: the stream is reset instead
        // (qoretechnologies/qore#7212)
        if (!sbd.data.empty() && sbd.content_length >= 0
                && sbd.provided + sbd.data.size() > static_cast<uint64_t>(sbd.content_length)) {
            session->noteLengthErrorLocked(stream_id, sbd, sbd.provided + sbd.data.size());
            return NGHTTP3_ERR_WOULDBLOCK;
        }
        if (!sbd.data.empty()) {
            if (veccnt > 0) {
                // Move staging data into sent_bufs for stable pointer lifetime.
                // ngtcp2 retains raw pointers to stream data in frame chain
                // entries for retransmission — the buffer must remain valid
                // until acked_stream_data fires or the stream is closed.
                sbd.sent_bufs.emplace_back(std::move(sbd.data));
                // data is now moved-from (empty), ready for new appends; a WebSocket pong kept while the staged data
                // was over its limit is staged now, so that it is provided next (issue #5900)
                sbd.data.clear();
                if (!sbd.pending_pong.empty() && !sbd.eof) {
                    sbd.data.swap(sbd.pending_pong);
                }
                auto& buf = sbd.sent_bufs.back();

                vec[0].base = const_cast<uint8_t*>(buf.data());
                vec[0].len = buf.size();
                ASYNC_IO_TRACE("QuicSession::h3ReadDataCallback PROVIDE session=%lld stream_id=%lld bytes=%zu eof=%d sent_bufs=%zu\n",
                    (long long)session->getSessionId(), (long long)stream_id,
                    buf.size(), sbd.eof, sbd.sent_bufs.size());
                printd(5, "h3ReadDataCallback() stream_id=" QLLD " providing %d bytes eof=%d sent_bufs=%d\n",
                    (int64)stream_id, (int)buf.size(), sbd.eof, (int)sbd.sent_bufs.size());

                // Notify waitForStreamDrain() that buffer space freed up
                session->notifyStreamDrain();

                // a handler-pushed body waits until this data is written (accountBodyWriteLocked(); qore#9520)
                sbd.provided += buf.size();
                if (sbd.eof) {
                    // content shorter than declared is not ended normally (qoretechnologies/qore#7212)
                    if (sbd.content_length >= 0 && sbd.provided != static_cast<uint64_t>(sbd.content_length)) {
                        session->noteLengthErrorLocked(stream_id, sbd, sbd.provided);
                        *pflags = 0;
                    } else {
                        *pflags = NGHTTP3_DATA_FLAG_EOF;
                    }
                } else {
                    *pflags = 0;
                }
                return 1;
            }
            // veccnt == 0: data available but no vec slots; signal "call again"
            *pflags = 0;
            return 0;
        }

        if (sbd.eof) {
            // content shorter than declared is not ended normally (qoretechnologies/qore#7212)
            if (sbd.content_length >= 0 && sbd.provided != static_cast<uint64_t>(sbd.content_length)) {
                session->noteLengthErrorLocked(stream_id, sbd, sbd.provided);
                return NGHTTP3_ERR_WOULDBLOCK;
            }
            // No data and EOF: signal end of stream
            *pflags = NGHTTP3_DATA_FLAG_EOF;
            return 0;
        }

        // No data available and not EOF: defer (WOULDBLOCK)
        ASYNC_IO_TRACE("QuicSession::h3ReadDataCallback WOULDBLOCK session=%lld stream_id=%lld sent_bufs=%zu\n",
            (long long)session->getSessionId(), (long long)stream_id, sbd.sent_bufs.size());
        printd(5, "h3ReadDataCallback() stream_id=" QLLD " WOULDBLOCK (no data, not eof)\n", (int64)stream_id);
        sbd.deferred = true;
        return NGHTTP3_ERR_WOULDBLOCK;
    }

    // Stream not found in either map — signal EOF
    *pflags = NGHTTP3_DATA_FLAG_EOF;
    return 0;
}

int QuicSession::h3AckedStreamDataCallback(nghttp3_conn* /* conn */, int64_t stream_id,
                                            uint64_t datalen, void* conn_user_data,
                                            void* /* stream_user_data */) {
    // Do NOT erase body_data_ here: nghttp3 may still hold a cached vec pointing
    // to the body data buffer.  Cleanup happens in streamCloseCallback after
    // nghttp3_conn_close_stream releases all internal references.

    // For streaming body data, free acknowledged sent buffers.  ngtcp2 retains
    // raw pointers to stream data in frame chain entries for retransmission, so
    // sent_bufs must stay alive until acknowledged here.
    auto* session = static_cast<QuicSession*>(conn_user_data);
    auto sit = session->streaming_body_data_.find(stream_id);
    if (sit != session->streaming_body_data_.end()) {
        auto& sbd = sit->second;
        sbd.front_acked += datalen;
        sbd.acked_total += datalen;
        session->conn_acked_total_ += datalen;
        bool released = false;
        while (!sbd.sent_bufs.empty() && sbd.front_acked >= sbd.sent_bufs.front().size()) {
            sbd.front_acked -= sbd.sent_bufs.front().size();
            sbd.sent_bufs.pop_front();
            released = true;
        }
        // a waiter for the stream's data to be sent (streamSendFlushed()) waits for its acknowledgement
        if (released && sbd.sent_bufs.empty()) {
            session->notifyStreamDrain();
        }
        ASYNC_IO_TRACE("QuicSession::h3AckedStreamDataCallback session=%lld stream_id=%lld datalen=%llu remaining_bufs=%zu pending=%zu\n",
            (long long)session->getSessionId(), (long long)stream_id,
            (unsigned long long)datalen, sbd.sent_bufs.size(), sbd.data.size());
        printd(5, "h3AckedStreamDataCallback() stream_id=" QLLD " datalen=%d remaining_bufs=%d\n",
            (int64)stream_id, (int)datalen, (int)sbd.sent_bufs.size());
        // a bounded body that has ended is done once its client has acknowledged all of it (qore#7653);
        // for a still-open body, hasActiveStreamInputStreams() stays true so processStreamInputStreams() ->
        // checkInputStreamSendBound() closes out the wait window in the same continuePoll() cycle
        if (sbd.eof && sbd.data.empty() && sbd.sent_bufs.empty()) {
            session->eraseBoundBody(stream_id);
        }
    } else if (!session->bound_bodies_.empty()) {
        // the data of a buffered body (qore#7653)
        auto bi = session->bound_bodies_.find(stream_id);
        if (bi != session->bound_bodies_.end() && bi->second.buffered_size) {
            bi->second.acked += datalen;
            session->conn_acked_total_ += datalen;
            if (bi->second.acked >= bi->second.buffered_size) {
                session->eraseBoundBody(stream_id);
            }
        }
    }

    return 0;
}

#if NGHTTP3_VERSION_NUM >= 0x010e00  // v1.14.0+: recv_settings2 with nghttp3_proto_settings
int QuicSession::h3RecvSettings2Callback(nghttp3_conn* /* conn */,
                                          const nghttp3_proto_settings* settings,
                                          void* conn_user_data) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    session->onRemoteSettings(settings->enable_connect_protocol);
    return 0;
}
#else
int QuicSession::h3RecvSettingsCallback(nghttp3_conn* /* conn */,
                                         const nghttp3_settings* settings,
                                         void* conn_user_data) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    session->onRemoteSettings(settings->enable_connect_protocol);
    return 0;
}
#endif

int QuicSession::h3ShutdownCallback(nghttp3_conn* /* conn */, int64_t id,
                                     void* conn_user_data) {
    auto* session = static_cast<QuicSession*>(conn_user_data);
    // Invariant: mtx_ is already held by the calling thread.
    // Call chain: readPacket() [acquires mtx_] -> ngtcp2_conn_read_pkt()
    //   -> nghttp3_conn_read_stream() -> h3ShutdownCallback()
    // goaway_max_stream_id_ is protected by mtx_ (not atomic), so this
    // write is safe only because the caller holds the lock.
    session->goaway_received_.store(true, std::memory_order_release);
    session->goaway_max_stream_id_ = id;
    // a client's requests in progress are not ended here: servers disagree on what the GOAWAY's stream ID names
    // (RFC 9114 section 5.2 and nghttp3 send the first stream not processed, Cloudflare's quiche the last one
    // processed), so a request it names may be one the server is answering.  A request the server does not process
    // is reset with H3_REQUEST_REJECTED (RFC 9114 section 4.1.1), which marks it rejected (streamCloseCallback()),
    // as curl relies on it; the connection takes no new request from now on (draining)
    return 0;
}

void QuicSession::setStreamInputStream(int64_t stream_id, InputStream* is, ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (isMarkedClosed() || isClosed()) {
        xsink->raiseException("QUIC-ERROR", "QUIC session is closed");
        return;
    }
    if (!is->isIoThreadSafe()) {
        xsink->raiseException("QUIC-ERROR", "InputStream is not I/O thread safe");
        return;
    }
    if (is->supportsNonBlockingIo() && is->getPollableDescriptor() < 0) {
        xsink->raiseException("QUIC-ERROR",
            "InputStream reports non-blocking I/O support but returned no pollable descriptor");
        return;
    }
    // the stream sends the content of a response whose headers were submitted for streaming, which has had no stream
    // and whose content has not ended: if this raises an exception, the caller's reference stays with the caller, and
    // the content that is being sent is not changed.  A body that has ended is not in the map any more, but its data
    // can still be in the staging buffer
    auto sit = streaming_body_data_.find(stream_id);
    if (sit == streaming_body_data_.end()) {
        if (isClosedStreamLocked(stream_id)) {
            xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send an InputStream on stream " QLLD ": the stream "
                "is closed", (int64)stream_id);
            return;
        }
        if (!responseSubmittedLocked(stream_id)) {
            xsink->raiseException("QUIC-HTTP3-ERROR", "no streaming response for stream " QLLD, (int64)stream_id);
            return;
        }
    }
    if (sit == streaming_body_data_.end() || sit->second.has_input_stream || sit->second.eof
            || stream_input_streams_.count(stream_id)) {
        xsink->raiseException("QUIC-ERROR", "response already submitted for stream " QLLD, (int64)stream_id);
        return;
    }
    auto it = stream_input_streams_.try_emplace(stream_id, is, unknown_stream_values_).first;
    try {
        // the body is charged to its client until the client has acknowledged it (qore#7653)
        addBoundBody(stream_id, 0);
    } catch (...) {
        stream_input_streams_.erase(it);
        throw;
    }
    sit->second.has_input_stream = true;
    has_active_input_streams_.store(true, std::memory_order_release);
    // the caller's reference; the session has its own
    is->deref(xsink);
    updateKeepAliveAfterStreamStateChangeLocked();
    printd(5, "QuicSession::setStreamInputStream() stream_id=" QLLD " pollable=%d fd=%d\n",
        (int64)stream_id, it->second.is_pollable, it->second.stream_fd);
}

bool QuicSession::hasActiveStreamInputStreams() const {
    return has_active_input_streams_.load(std::memory_order_acquire);
}

void QuicSession::setInputStreamSendBound(int64_t min_rate, int64_t window_ms, int64_t stall_ms,
        bool listener_default) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    // a listener's default applies until the bounds are set for the connection itself (qore#7653)
    if (pump_bound_explicit_ || (listener_default && pump_bound_set_)) {
        return;
    }
    pump_bound_set_ = true;
    pump_bound_explicit_ = !listener_default;
    pump_stall_ms_ = 30 * 60 * 1000;
    // the rate of a listener's default is a floor for the bounds that are set for the connection itself: bounds without
    // a rate, or whose rate is not stricter on both terms (a higher rate in a window that is not longer), keep it, as
    // the connection's rate also covers the streams of the other handlers on the connection (qore#7280)
    if (min_rate > 0 && window_ms > 0 && (listener_default || !pump_listener_min_rate_
            || (min_rate > pump_listener_min_rate_ && window_ms <= pump_listener_window_ms_))) {
        if (listener_default) {
            pump_listener_min_rate_ = min_rate;
            pump_listener_window_ms_ = window_ms;
        }
        // the rate of the bounds is the connection's: it replaces a rate that a send of a handler thread brought,
        // with a new measurement
        pump_send_rate_ = SendRateWindow(min_rate, window_ms);
        // acknowledgements come in steps of the client's flow-control window; the I/O thread checks at least every
        // check interval, so a longer time between checks is its own delay
        pump_send_rate_.enableProgressSteps();
        pump_send_rate_.setMaxWaitCharge(2 * pump_send_rate_.getCheckIntervalMs());
        pump_rate_set_ = true;
        pump_rate_bounds_ = true;
    }
    // bounds without a rate keep a rate that a send brought: a listener without a rate never disables the rate of a
    // handler (qore#7280)
    if (stall_ms > 0) {
        pump_stall_ms_ = stall_ms;
    }
#ifdef DEBUG
    // tests of the stall bound set a short one (dbg_quic_stall_timeout(); qore#9520)
    if (int64_t dbg_stall_ms = qore_dbg_quic_stall_timeout_ms.load(std::memory_order_acquire)) {
        pump_stall_ms_ = dbg_stall_ms;
    }
#endif
}

void QuicSession::setSendRateUnlocked(int64_t min_rate, int64_t window_ms) {
    // a connection with a rate (its bounds', or one that a send brought) keeps it; no rate leaves the connection
    // without one, so that a later send that brings a rate sets it (qore#7280)
    if (pump_rate_set_ || min_rate <= 0 || window_ms <= 0) {
        return;
    }
    pump_rate_set_ = true;
    pump_send_rate_ = SendRateWindow(min_rate, window_ms);
    // acknowledgements come in steps of the client's flow-control window; the I/O thread and the waiting senders
    // check at least every check interval, so a longer time between checks is their own delay
    pump_send_rate_.enableProgressSteps();
    pump_send_rate_.setMaxWaitCharge(2 * pump_send_rate_.getCheckIntervalMs());
}

bool QuicSession::isConnectionWaitingUnlocked(int64_t except) const {
    for (int64_t id : send_rate_waiters_) {
        if (id != except) {
            return true;
        }
    }
    // the bodies are charged only by the rate of the bounds: a rate that a send brought is not the listener's
    // (qore#7280)
    if (!pump_rate_bounds_) {
        return false;
    }
    for (auto& [stream_id, b] : bound_bodies_) {
        if (isBoundBodyWaiting(stream_id, b)) {
            return true;
        }
    }
    return false;
}

bool QuicSession::updateSendRateUnlocked(int64_t now_ms, std::vector<int64_t>& ended, int64_t leaving) {
    if (!pump_send_rate_.enabled()) {
        return false;
    }
    // a send that ends its wait with this update waited until now
    bool was_waiting = leaving >= 0 && send_rate_waiters_.count(leaving);
    // waiting from now on: the other sends of handler threads, and the bodies that the bounds charge
    bool waiting = isConnectionWaitingUnlocked(was_waiting ? leaving : -1);
    if (!pump_send_rate_.update(static_cast<int64_t>(conn_acked_total_), waiting, now_ms)) {
        return false;
    }
    // a debt that no waiting body ends is not left for a later, unrelated wait
    if (!(waiting || was_waiting)) {
        pump_send_rate_.restart();
        return false;
    }
    // only the rate of the bounds ends bodies (see isConnectionWaitingUnlocked())
    for (auto& [stream_id, b] : bound_bodies_) {
        if (!pump_rate_bounds_) {
            break;
        }
        if (!isBoundBodyWaiting(stream_id, b) || std::find(ended.begin(), ended.end(), stream_id) != ended.end()) {
            continue;
        }
        // a body whose handler waits for the client (StreamSendBound::send()) is not ended here: the handler is told
        // of the verdict below (STREAM-SEND-TIMEOUT with the rate that decided) and ends the stream itself, as a
        // reset first would give it a stream error instead (qore#9520, qore#7280)
        if (send_rate_waiters_.count(stream_id)) {
            continue;
        }
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: HTTP/3 response body on stream %lld ended: the "
            "client took less than the minimum rate of %lld bytes/s", (long long)session_id_, (long long)stream_id,
            (long long)pump_send_rate_.getMinRate());
        ended.push_back(stream_id);
    }
    // the waiting sends of handler threads end when they check next
    send_rate_ended_.insert(send_rate_waiters_.begin(), send_rate_waiters_.end());
    send_rate_waiters_.clear();
    // the next waits start a new measurement: they are not charged for the ended bodies
    pump_send_rate_.restart();
    return true;
}

void QuicSession::endBoundBodiesUnlocked(const std::vector<int64_t>& ended) {
    for (int64_t stream_id : ended) {
        // a pumped body reads nothing more
        auto iit = stream_input_streams_.find(stream_id);
        if (iit != stream_input_streams_.end()) {
            iit->second.eof = true;
        }
        // cancelStream() removes the body from the bounds; it is removed here as well for a stream that is gone
        eraseBoundBody(stream_id);
        cancelStreamOnIoThreadLocked(stream_id, NGHTTP3_H3_REQUEST_CANCELLED);
    }
}

void QuicSession::cancelStreamOnIoThreadLocked(int64_t stream_id, uint64_t app_error_code) {
    // cancelStream() releases the stream's record, which keeps a closed session for the handler while its dispatch
    // runs (hasHandlerStreams()).  The handler did not ask for the cancel: it can still read, send on or end its
    // stream, so the session is kept for it until its dispatch returns (cleanupStream()).  A tunnel whose dispatch has
    // returned is not added, as no other cleanupStream() call follows: its connection's record keeps the session
    auto sit = streams_.find(stream_id);
    if (is_server_ && sit != streams_.end() && sit->second->dispatched && !sit->second->tunnel_released) {
        try {
            engine_cancelled_streams_.insert(stream_id);
        } catch (const std::bad_alloc&) {
            // without the memory for it, the session can be removed before the dispatch returns
        }
    }
    auto bit = streaming_body_data_.find(stream_id);
    if (bit != streaming_body_data_.end()) {
        bit->second.engine_cancelled = true;
    }
    ExceptionSink cancel_xsink;
    cancelStream(stream_id, app_error_code, &cancel_xsink);
    cancel_xsink.clear();
    // a send that waits for room on the stream is told that the stream has ended (waitForStreamDrain())
    notifyStreamDrain();
}

bool QuicSession::hasRunningDispatchLocked() const {
    if (!engine_cancelled_streams_.empty()) {
        return true;
    }
    for (const auto& i : streams_) {
        // tunnel_released: the dispatch of the tunnel has returned; its connection has a record in ws_close_records_
        if (i.second->dispatched && !i.second->tunnel_released) {
            return true;
        }
    }
    return false;
}

#ifdef DEBUG
void QuicSession::dbgNoteKept() {
    if (!dbg_kept_.exchange(true, std::memory_order_acq_rel)) {
        // dbg_quic_wait_session() (qore#9740)
        qore_dbg_quic_notify_idle_waiters();
    }
}

bool QuicSession::dbgHasPeerReset() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    for (const auto& i : peer_reset_streams_) {
        if (i.second != NGHTTP3_H3_NO_ERROR) {
            return true;
        }
    }
    return false;
}
#endif

bool QuicSession::hasHandlerStreams() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (hasRunningDispatchLocked()) {
        return true;
    }
    for (const auto& i : ws_close_records_) {
        if (isCloseRecordInUse(i.second)) {
            return true;
        }
    }
    return false;
}

void QuicSession::noteHandlerDone(int64_t stream_id) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    auto it = ws_close_records_.find(stream_id);
    if (it != ws_close_records_.end()) {
        it->second->setHandlerDone();
        // the stream was released while the connection still used it (releaseCloseRecordLocked())
        if (it->second->isStreamReleased()) {
            ws_close_records_.erase(it);
        }
#ifdef DEBUG
        // dbg_quic_wait_session() (qore#9740)
        qore_dbg_quic_notify_idle_waiters();
#endif
    }
}

bool QuicSession::checkStreamSendRate(int64_t stream_id, bool waiting, int64_t min_rate, int64_t window_ms,
        bool& verdict) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    verdict = false;
    setSendRateUnlocked(min_rate, window_ms);
    if (send_rate_ended_.erase(stream_id)) {
        return true;
    }
    // a send without a rate of its own is covered only by the rate of the connection's bounds (its listener's); a
    // rate that another send brought covers the sends that bring a rate (qore#7280)
    if (min_rate <= 0 && !pump_rate_bounds_) {
        endSendRateWaitUnlocked(stream_id);
        return false;
    }
    // only an open stream waits: a wait registered for another one would never be ended by its close
    if (waiting && open_bidi_streams_.count(stream_id)) {
        send_rate_waiters_.insert(stream_id);
    }
    std::vector<int64_t> ended;
    verdict = updateSendRateUnlocked(sendRateNowMs(), ended, waiting ? -1 : stream_id);
    if (!waiting) {
        send_rate_waiters_.erase(stream_id);
    }
    // a send that is done is told of a verdict that it waited for as well
    bool rv = send_rate_ended_.erase(stream_id);
    // on the I/O thread: the bodies that the verdict ends are cancelled now
    endBoundBodiesUnlocked(ended);
    return rv;
}

void QuicSession::endSendRateWaitUnlocked(int64_t stream_id) {
    send_rate_ended_.erase(stream_id);
    if (!send_rate_waiters_.count(stream_id)) {
        return;
    }
    if (pump_send_rate_.enabled()) {
        bool waiting = isConnectionWaitingUnlocked(stream_id);
        // a verdict is not reached here; with other waits it is reached by their next check, and without one the
        // debt is not left for a later, unrelated wait
        if (pump_send_rate_.update(static_cast<int64_t>(conn_acked_total_), waiting,
                sendRateNowMs()) && !waiting) {
            pump_send_rate_.restart();
        }
    }
    send_rate_waiters_.erase(stream_id);
}

void QuicSession::updateActiveInputStreams() {
    has_active_input_streams_.store(!stream_input_streams_.empty() || !bound_bodies_.empty(),
        std::memory_order_release);
}

void QuicSession::addBoundBody(int64_t stream_id, uint64_t buffered_size, bool handler_pushed) {
    // a body is bounded only while the bounds are set: without them it is not bounded, as before (qore#7653)
    if (!pump_bound_set_ || !is_server_) {
        return;
    }
    BoundBody& b = bound_bodies_[stream_id];
    b = BoundBody();
    b.buffered_size = buffered_size;
    b.handler_pushed = handler_pushed;
    has_active_input_streams_.store(true, std::memory_order_release);
}

void QuicSession::eraseBoundBody(int64_t stream_id) {
    if (bound_bodies_.erase(stream_id)) {
        updateActiveInputStreams();
        endSendRateWaitIfIdleUnlocked();
    }
}

void QuicSession::endSendRateWaitIfIdleUnlocked() {
    // the last body or send that waited for the client has left: the session leaves the I/O thread's check of its
    // bodies, so the end of the wait is recorded now; otherwise the window stayed waiting, and the next body was
    // charged for the idle time before it, so that a long-lived connection with many small responses ran out of credit
    // and had a small response cancelled as soon as it waited (qorus#1335).  The measurement is kept across the waits,
    // so that a client cannot reset it with each response; a verdict that no waiting body ends is not left for a
    // later, unrelated wait, as when a send of a handler thread leaves
    if (!pump_send_rate_.enabled() || isConnectionWaitingUnlocked(-1)) {
        return;
    }
    if (pump_send_rate_.update(static_cast<int64_t>(conn_acked_total_), false,
            sendRateNowMs())) {
        pump_send_rate_.restart();
    }
}

uint64_t QuicSession::getBoundBodyAcked(int64_t stream_id, const BoundBody& b) const {
    if (b.buffered_size) {
        return b.acked;
    }
    auto it = streaming_body_data_.find(stream_id);
    if (it == streaming_body_data_.end()) {
        return 0;
    }
    return b.handler_pushed ? it->second.written : it->second.acked_total;
}

bool QuicSession::isBoundBodyWaiting(int64_t stream_id, const BoundBody& b) const {
    // a buffered body waits until its client has acknowledged all its data (qore#7653)
    if (b.buffered_size) {
        return b.acked < b.buffered_size;
    }
    auto it = streaming_body_data_.find(stream_id);
    if (it == streaming_body_data_.end()) {
        return false;
    }
    if (b.handler_pushed) {
        // A handler-pushed HTTP/3 stream (submitQuicStreamData, SSE, WebSocket, Connect) is charged while it has data
        // that ngtcp2 has not written to the network: staged in streaming_body_data_, or provided to nghttp3 but held
        // back by the client's flow-control credit or the congestion window, matching HTTP/2, whose chunk waits until
        // its DATA frames are written to the socket.  The wait for the client's acknowledgements of written data is
        // not charged: charging it drains credit by RTT * min_rate on every small write and falsely resets healthy
        // long-lived streams (qore#9520).
        return !it->second.data.empty() || it->second.written < it->second.provided;
    }
    // a pumped body waits while it has data that its client has not acknowledged, also after its source has ended
    // (qore#7653); with none, it waits for its source
    return !it->second.data.empty() || !it->second.sent_bufs.empty();
}

int QuicSession::getInputStreamPollTimeoutMs() const {
    // no lock on the I/O thread's hot path without a bounded body
    if (!hasActiveStreamInputStreams()) {
        return -1;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!pump_bound_set_) {
        return -1;
    }
    int64_t now = sendRateNowMs();
    int64_t rv = -1;
    for (auto& [stream_id, b] : bound_bodies_) {
        if (!isBoundBodyWaiting(stream_id, b)) {
            continue;
        }
        // a body that waits but was not seen yet is seen at the next check, not a whole stall time later
        int64_t t = b.bound_progress_ms ? b.bound_progress_ms + pump_stall_ms_ - now : 1;
        if (pump_rate_bounds_ && pump_send_rate_.enabled() && pump_send_rate_.getCheckIntervalMs() < t) {
            t = pump_send_rate_.getCheckIntervalMs();
        }
        if (rv < 0 || t < rv) {
            rv = t;
        }
    }
    if (rv < 0) {
        return -1;
    }
    return rv < 1 ? 1 : (rv > INT_MAX ? INT_MAX : static_cast<int>(rv));
}

void QuicSession::checkInputStreamSendBound() {
    if (!pump_bound_set_ && send_rate_waiters_.empty()) {
        return;
    }
#ifdef DEBUG
    // dbg_quic_pause_bound_checks(): no check runs, as when no event wakes the connection (qore#9520)
    if (qore_dbg_quic_pause_checks_session.load(std::memory_order_acquire) == session_id_) {
        return;
    }
#endif
    int64_t now = sendRateNowMs();
    // the streams whose bodies end, which are cancelled after the iterations
    std::vector<int64_t> ended;
    // a pumped body whose client acknowledged all its data before its source ended gets no more acknowledgements:
    // it is done (qore#7653); updateSendRateUnlocked() below closes out the connection's wait if idle
    for (auto i = bound_bodies_.begin(); i != bound_bodies_.end();) {
        if (!i->second.buffered_size) {
            auto sit = streaming_body_data_.find(i->first);
            if (sit != streaming_body_data_.end() && sit->second.eof && sit->second.data.empty()
                    && sit->second.sent_bufs.empty()) {
                i = bound_bodies_.erase(i);
                continue;
            }
        }
        ++i;
    }
    updateActiveInputStreams();
    for (auto& [stream_id, b] : bound_bodies_) {
        if (!isBoundBodyWaiting(stream_id, b)) {
            b.bound_progress_ms = 0;
            continue;
        }
        int64_t acked = static_cast<int64_t>(getBoundBodyAcked(stream_id, b));
        if (!b.bound_progress_ms || acked > b.bound_acked) {
            b.bound_acked = acked;
            b.bound_progress_ms = now;
            continue;
        }
        if (now - b.bound_progress_ms >= pump_stall_ms_) {
            qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: HTTP/3 response body on stream %lld ended: "
                "the client acknowledged no data for %lld ms", (long long)session_id_, (long long)stream_id,
                (long long)(now - b.bound_progress_ms));
            ended.push_back(stream_id);
        }
    }
    // the minimum rate of the connection, across its streams, while a body or a send of a handler thread waits for
    // the client
    updateSendRateUnlocked(now, ended);
    endBoundBodiesUnlocked(ended);
}

// errors are the streams' own: none is raised to the caller (qore#7434)
void QuicSession::processStreamInputStreams(ExceptionSink* /* xsink */) {
    if (isMarkedClosed() || isClosed()) {
        cleanupStreamInputStreams();
        return;
    }
    std::unique_lock<QuicSessionMutex> lock(mtx_);
    if (isMarkedClosed() || isClosed()) {
        lock.unlock();
        cleanupStreamInputStreams();
        return;
    }
    // the bounds of the bodies are checked first, so that a body that ends is cleaned up in this pass (qore#7280)
    checkInputStreamSendBound();
    printd(5, "QuicSession::processStreamInputStreams() stream_count=%d\n",
        (int)stream_input_streams_.size());
    for (auto& [stream_id, info] : stream_input_streams_) {
        if (info.eof) {
            continue;
        }
        // an error of one stream (its InputStream, or a send to a stream that the peer reset) ends that stream
        // only: raised to the caller, it would end the listener's operation, and so every connection of the
        // listener (qore#7434)
        ExceptionSink stream_xsink;
        processStreamInputStream(stream_id, info, &stream_xsink);
        if (stream_xsink) {
            QoreStringValueHelper err(stream_xsink.getExceptionErr());
            // a stream that the client reset or that has closed is expected; any other error is the body's own
            bool peer_end = !strcmp(err->c_str(), "QUIC-STREAM-RESET")
                || !strcmp(err->c_str(), "QUIC-STREAM-CLOSED");
            if (peer_end) {
                printd(5, "QuicSession::processStreamInputStreams() session %lld: stream %lld ended by the peer: "
                    "%s\n", (long long)session_id_, (long long)stream_id, err->c_str());
            } else {
                qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: ending the response body of stream "
                    "%lld after an error: %s", (long long)session_id_, (long long)stream_id, err->c_str());
            }
            stream_xsink.clear();
            info.eof = true;
            // the client is told that the response ends early, so that a short body is not taken for a complete
            // one; the request's entry in streams_ is usually gone by now, which cancelStream() does not need, and
            // a stream that ngtcp2 or nghttp3 no longer knows is ignored there
            cancelStreamOnIoThreadLocked(stream_id, NGHTTP3_H3_INTERNAL_ERROR);
        }
    }

    // Clean up completed streams (unassignThread + erase)
    bool erased = false;
    for (auto it = stream_input_streams_.begin(); it != stream_input_streams_.end(); ) {
        if (it->second.eof) {
            if (it->second.claim_tid >= 0) {
                ExceptionSink tmp;
                it->second.input_stream->unassignThreadOf(it->second.claim_tid, &tmp);
                assert(!tmp);
                tmp.clear();
                it->second.claim_tid = -1;
            }
            // released after the locks, as it can run code; no check finds it in the session from here on
            EndedQuicReferences ended;
            ended.input_stream = it->second.input_stream.release();
            it = stream_input_streams_.erase(it);
            mtx_.releaseUnlocked(std::move(ended));
            erased = true;
        } else {
            ++it;
        }
    }
    updateActiveInputStreams();
    if (erased) {
        updateKeepAliveAfterStreamStateChangeLocked();
    }
}

void QuicSession::processStreamInputStream(int64_t stream_id, StreamInputStreamInfo& info, ExceptionSink* xsink) {
    // Backpressure: skip if staging buffer full
    auto it = streaming_body_data_.find(stream_id);
    if (it != streaming_body_data_.end()) {
        if (it->second.data.size() > QUIC_MAX_STREAM_BODY) {
            return;
        }
    }

    // Thread reassignment (first call only)
    if (info.claim_tid < 0) {
        info.input_stream->reassignThread(xsink);
        if (*xsink) {
            return;
        }
        info.claim_tid = q_gettid();
    }

    // Read one chunk
    if (info.is_pollable) {
        // readNonBlock() returns 0 both at the end and when a read would block, so a descriptor that can wait is
        // read only when it is readable; one that is not is waited for through getExtraFds() (qore#7628)
        if (!info.is_regular_file) {
            int ready = qore_file_stream_ready_now(info.stream_fd, POLLIN);
            if (ready < 0) {
                xsink->raiseErrnoException("QUIC-ERROR", errno, "poll() on the response body's descriptor failed");
                return;
            }
            if (!ready) {
                return;
            }
        }
        SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
        if (chunk->preallocate(65536, xsink)) {
            return;
        }
        int64 count = info.input_stream->checkCount(info.input_stream->readNonBlock(
            const_cast<void*>(chunk->getPtr()), 65536, xsink), 65536, xsink);
        if (*xsink) {
            return;
        }
        if (count == 0) {
            // EOF
            info.eof = true;
            sendStreamData(stream_id, nullptr, 0, true, xsink);
        } else {
            chunk->setSize(count);
            sendStreamData(stream_id, chunk->getPtr(), count, false, xsink);
        }
        return;
    }
    // Non-pollable (memory streams) — readHelper never blocks
    SimpleRefHolder<BinaryNode> chunk(info.input_stream->readHelper(65536, xsink));
    if (*xsink) {
        printd(1, "QuicSession::processStreamInputStream() stream_id=" QLLD " readHelper exception\n",
            (int64)stream_id);
        return;
    }
    if (!chunk || !chunk->size()) {
        printd(5, "QuicSession::processStreamInputStream() stream_id=" QLLD " EOF\n", (int64)stream_id);
        info.eof = true;
        sendStreamData(stream_id, nullptr, 0, true, xsink);
    } else {
        printd(5, "QuicSession::processStreamInputStream() stream_id=" QLLD " read %d bytes, calling "
            "sendStreamData\n", (int64)stream_id, (int)chunk->size());
        sendStreamData(stream_id, chunk->getPtr(), chunk->size(), false, xsink);
    }
}

void QuicSession::cleanupStreamInputStreams() {
    // Thread-safe and idempotent: called on session close/abort/reap while another thread may
    // still hold a shared_ptr<QuicSession>, and as a backstop from ~QuicSession()
    // (qore#8547, qore#9115).  Swap the map out AND execute every lock-free atomic
    // unassignThreadOf() CAS under mtx_ so any concurrent caller of cleanupStreamInputStreams()
    // that acquires mtx_ and observes an empty map is strictly serialized AFTER every stream's
    // recorded TID has been released.  Keep potentially reentrant stream reference destruction
    // outside mtx_ and the lock of the socket (releaseUnlocked() below).
    std::unordered_map<int64_t, StreamInputStreamInfo> streams_to_release;
    {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        streams_to_release.swap(stream_input_streams_);
        bound_bodies_.clear();
        has_active_input_streams_.store(false, std::memory_order_release);
#ifdef DEBUG
        if (!streams_to_release.empty()) {
            if (qore_dbg_stream_cleanup_hold_hook_t hook =
                    qore_dbg_stream_cleanup_hold_hook.load(std::memory_order_acquire)) {
                hook("quic");
            }
        }
#endif
        for (auto& [stream_id, info] : streams_to_release) {
            if (info.claim_tid >= 0) {
                ExceptionSink tmp;
                info.input_stream->unassignThreadOf(info.claim_tid, &tmp);
                assert(!tmp);
                info.claim_tid = -1;
                if (tmp) {
                    tmp.clear();
                }
            }
        }
    }
    for (auto& i : streams_to_release) {
        EndedQuicReferences ended;
        ended.input_stream = i.second.input_stream.release();
        mtx_.releaseUnlocked(std::move(ended));
    }
}

bool QuicSession::needsTimedInputStreamPass() const {
    if (!hasActiveStreamInputStreams()) {
        return false;
    }
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    for (auto& [stream_id, info] : stream_input_streams_) {
        if (info.eof) {
            continue;
        }
        auto it = streaming_body_data_.find(stream_id);
        if (it != streaming_body_data_.end() && it->second.data.size() > QUIC_MAX_STREAM_BODY) {
            continue;
        }
        if (!info.is_pollable || info.stream_fd < 0 || info.is_regular_file) {
            return true;
        }
    }
    return false;
}

void QuicSession::getExtraFds(std::vector<std::pair<int, int>>& extra_fds) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    for (auto& [stream_id, info] : stream_input_streams_) {
        // a regular file is always ready, so waiting for it would wake the operation at once while the stream cannot
        // send; it is read when the operation runs, as a stream that is not pollable (see processStreamInputStreams())
        if (info.eof || !info.is_pollable || info.stream_fd < 0 || info.is_regular_file) {
            continue;
        }
        // a stream whose staging buffer is full waits for the peer's credit, which comes as a packet on the socket;
        // waiting for its readable source as well would wake the operation at once, again and again, without a read
        // (qoretechnologies/qore#7654)
        auto it = streaming_body_data_.find(stream_id);
        if (it != streaming_body_data_.end() && it->second.data.size() > QUIC_MAX_STREAM_BODY) {
            continue;
        }
        extra_fds.push_back({info.stream_fd, SOCK_POLLIN});
    }
}

// ===== QUIC Variable-Length Integer Encoding (RFC 9000 §16) =====

size_t QuicSession::encodeVarInt(uint8_t* buf, uint64_t value) {
    if (value <= 63) {
        buf[0] = static_cast<uint8_t>(value);
        return 1;
    }
    if (value <= 16383) {
        buf[0] = static_cast<uint8_t>(0x40 | (value >> 8));
        buf[1] = static_cast<uint8_t>(value & 0xff);
        return 2;
    }
    if (value <= 1073741823) {
        buf[0] = static_cast<uint8_t>(0x80 | (value >> 24));
        buf[1] = static_cast<uint8_t>((value >> 16) & 0xff);
        buf[2] = static_cast<uint8_t>((value >> 8) & 0xff);
        buf[3] = static_cast<uint8_t>(value & 0xff);
        return 4;
    }
    if (value <= 4611686018427387903ULL) {
        buf[0] = static_cast<uint8_t>(0xc0 | (value >> 56));
        buf[1] = static_cast<uint8_t>((value >> 48) & 0xff);
        buf[2] = static_cast<uint8_t>((value >> 40) & 0xff);
        buf[3] = static_cast<uint8_t>((value >> 32) & 0xff);
        buf[4] = static_cast<uint8_t>((value >> 24) & 0xff);
        buf[5] = static_cast<uint8_t>((value >> 16) & 0xff);
        buf[6] = static_cast<uint8_t>((value >> 8) & 0xff);
        buf[7] = static_cast<uint8_t>(value & 0xff);
        return 8;
    }
    return 0;  // value too large
}

size_t QuicSession::decodeVarInt(const uint8_t* data, size_t datalen, uint64_t& value) {
    if (datalen == 0) {
        return 0;
    }
    uint8_t prefix = data[0] >> 6;
    size_t len = 1ULL << prefix;
    if (datalen < len) {
        return 0;  // truncated
    }
    value = data[0] & 0x3f;
    for (size_t i = 1; i < len; ++i) {
        value = (value << 8) | data[i];
    }
    return len;
}

size_t QuicSession::varIntLen(uint64_t value) {
    if (value <= 63) {
        return 1;
    }
    if (value <= 16383) {
        return 2;
    }
    if (value <= 1073741823) {
        return 4;
    }
    return 8;
}

// ===== QUIC Datagram Support (RFC 9221/9297) =====

int QuicSession::recvDatagramCallback(ngtcp2_conn* conn, uint32_t flags,
                                       const uint8_t* data, size_t datalen,
                                       void* user_data) {
    auto* session = static_cast<QuicSession*>(user_data);

    // Decode the quarter-stream-ID from the datagram payload (RFC 9297 §4)
    uint64_t quarter_stream_id;
    size_t varint_len = decodeVarInt(data, datalen, quarter_stream_id);
    if (varint_len == 0) {
        printd(2, "recvDatagramCallback(): datagram too short to decode quarter-stream-ID "
            "(len=%zu)\n", datalen);
        return 0;  // silently discard malformed datagrams
    }

    // Convert quarter-stream-ID back to stream ID; guard against overflow
    if (quarter_stream_id > static_cast<uint64_t>(INT64_MAX) / 4) {
        printd(2, "recvDatagramCallback(): quarter-stream-ID %" PRIu64
            " would overflow stream_id\n", quarter_stream_id);
        return 0;  // silently discard
    }
    int64_t stream_id = static_cast<int64_t>(quarter_stream_id * 4);

    // Extract payload after the quarter-stream-ID
    const uint8_t* payload = data + varint_len;
    size_t payload_len = datalen - varint_len;

    // Route to per-stream datagram queue.  If a handler has registered an async
    // Qore Queue for this stream via registerDatagramQueue(), push the datagram
    // there directly (handler wakes via Queue::get()); otherwise fall back to the
    // internal deque + CV path for legacy Socket::readQuicDatagram() callers.
    try {
        // the callbacks of ngtcp2 run with mtx_ held, which the state of the streams needs
        std::lock_guard<QuicSessionMutex> lock(session->mtx_);
        bool pushed_to_qqueue = false;
        bool dropped = false;
        {
            std::lock_guard<std::mutex> lg(session->datagram_mutex_);
            auto qit = session->datagram_qqueues_.find(stream_id);
            pushed_to_qqueue = qit != session->datagram_qqueues_.end();
            if (!session->canTakeDatagramLocked(stream_id, pushed_to_qqueue)) {
                return 0;
            }
            if (pushed_to_qqueue) {
                dropped = !session->pushDatagram(*qit->second.dq, payload, payload_len);
            } else if (session->kept_datagrams_ >= session->datagram_limits_.kept
                    || session->kept_datagram_bytes_ + payload_len > session->datagram_limits_.kept_bytes
                    || session->connectionDatagramsFull(payload_len)) {
                dropped = true;
            } else {
                session->datagram_queues_[stream_id].emplace_back(payload, payload + payload_len);
                ++session->kept_datagrams_;
                session->kept_datagram_bytes_ += payload_len;
            }
        }

        if (dropped) {
            session->noteDatagramsDropped(stream_id, 1);
            return 0;
        }
        if (pushed_to_qqueue) {
            // Queue has its own CV; no generation counter work needed.
            return 0;
        }

        // Internal deque path: signal controller-backed Socket::readQuicDatagram() waiters.
        session->notifyDatagramData();
    } catch (...) {
        // C callback — must not propagate C++ exceptions through ngtcp2's C code
        printd(0, "recvDatagramCallback(): exception while queuing datagram "
            "(stream_id=" QLLD ")\n", (int64)stream_id);
    }

    return 0;
}

bool QuicSession::canTakeDatagramLocked(int64_t stream_id, bool queued) const {
    if (!is_server_) {
        // a client knows the streams that it has opened; the last datagrams of a stream can arrive after its end
        if (stream_id > max_bidi_stream_id_ || application_reads_no_datagrams_) {
            return false;
        }
        if (queued) {
            // the registration ends when the application cancels or releases the stream
            return true;
        }
        if (application_releases_streams_) {
            return application_streams_.count(stream_id) > 0;
        }
        return !released_open_streams_.count(stream_id) && !cancelled_requests_.count(stream_id)
            && (open_bidi_streams_.count(stream_id) || streams_.count(stream_id));
    }
    // what remains is a stream that is open, whether or not its request has been handed over, or one that is newer than
    // all that have opened, whose first packet can arrive after the datagram.  The other reordered case is not told
    // apart from a closed stream: if stream 8 has opened before the first packet of stream 4, a datagram for stream 4
    // is dropped, as the network may drop it
    return stream_id / 4 < client_bidi_stream_limit_ && !isClosedStreamLocked(stream_id)
        && !cancelled_server_tunnels_.count(stream_id) && !cancelled_requests_.count(stream_id)
        && !released_open_streams_.count(stream_id);
}

void QuicSession::dropDatagrams(int64_t stream_id) {
    std::lock_guard<std::mutex> lg(datagram_mutex_);
    auto it = datagram_queues_.find(stream_id);
    if (it == datagram_queues_.end()) {
        return;
    }
    kept_datagrams_ -= it->second.size();
    for (const auto& d : it->second) {
        kept_datagram_bytes_ -= d.size();
    }
    datagram_queues_.erase(it);
}

void QuicSession::updateDatagramQueue(DatagramQueue& dq) {
    size_t count = dq.watch->size();
    while (dq.sizes.size() > count) {
        dq.bytes -= dq.sizes.front();
        queued_datagram_bytes_ -= dq.sizes.front();
        dq.sizes.pop_front();
    }
}

std::unordered_map<Queue*, QuicSession::DatagramQueue>::iterator QuicSession::forgetDatagramQueue(
        std::unordered_map<Queue*, DatagramQueue>::iterator it) {
    assert(!it->second.registrations);
    queued_datagram_bytes_ -= it->second.bytes;
    it->second.watch->remove();
    return datagram_queue_info_.erase(it);
}

void QuicSession::updateDatagramQueues() {
    for (auto it = datagram_queue_info_.begin(); it != datagram_queue_info_.end();) {
        updateDatagramQueue(it->second);
        if (!it->second.registrations && !it->second.bytes) {
            it = forgetDatagramQueue(it);
        } else {
            ++it;
        }
    }
}

bool QuicSession::connectionDatagramsFull(size_t len) {
    if (kept_datagram_bytes_ + queued_datagram_bytes_ + len <= datagram_limits_.connection_bytes) {
        return false;
    }
    // the consumers of the other streams can have read theirs since
    updateDatagramQueues();
    return kept_datagram_bytes_ + queued_datagram_bytes_ + len > datagram_limits_.connection_bytes;
}

bool QuicSession::pushDatagram(DatagramQueue& dq, const uint8_t* data, size_t len) {
    assert(dq.registrations);
    updateDatagramQueue(dq);
    // the number is that of all values in the Queue, whoever pushed them
    if (dq.queue->getMax() <= 0
            && (dq.watch->size() >= datagram_limits_.queued || dq.bytes + len > datagram_limits_.queued_bytes)) {
        return false;
    }
    if (connectionDatagramsFull(len)) {
        return false;
    }
    SimpleRefHolder<BinaryNode> bin(new BinaryNode());
    if (len) {
        bin->append(data, len);
    }
    // the Queue takes the reference unless it is full.  The size is noted first, so that no allocation can fail between
    // the push and the note; it is taken back if the datagram is not pushed
    dq.sizes.push_back(static_cast<uint32_t>(len));
    QoreQueue::TryPushResult rc = QoreQueue::QTP_FULL;
    try {
        ExceptionSink xsink;
        rc = qore_queue_ops(dq.queue).tryPush(&xsink, *bin);
        xsink.clear();
    } catch (...) {
        dq.sizes.pop_back();
        throw;
    }
    if (rc != QoreQueue::QTP_PUSHED) {
        dq.sizes.pop_back();
        if (rc == QoreQueue::QTP_FULL) {
            return false;
        }
        // a Queue that is deleted or in an error state took the reference, but does not keep the datagram
        bin.release();
        return true;
    }
    bin.release();
    dq.bytes += len;
    queued_datagram_bytes_ += len;
    return true;
}

void QuicSession::pushDatagramEnd(DatagramQueue& dq) noexcept {
    // the end is noted as an entry without bytes, so that the count of the datagrams before and after it stays right
    bool noted = false;
    try {
        dq.sizes.push_back(0);
        noted = true;
        ExceptionSink xsink;
        QoreQueue::TryPushResult rc = qore_queue_ops(dq.queue).tryPush(&xsink, QoreValue(), true);
        xsink.clear();
        if (rc == QoreQueue::QTP_PUSHED) {
            return;
        }
    } catch (...) {
        printd(0, "QuicSession::pushDatagramEnd(): no memory for the end\n");
    }
    if (noted) {
        dq.sizes.pop_back();
    }
}

Queue* QuicSession::endDatagramRegistration(const DatagramRegistration& r) {
    Queue* queue = r.queue;
    DatagramQueue& dq = *r.dq;
    assert(dq.registrations);
    if (!--dq.registrations) {
        // the datagrams that have not been read still count for the connection
        updateDatagramQueue(dq);
        if (!dq.bytes) {
            forgetDatagramQueue(datagram_queue_info_.find(queue));
        }
    }
    return queue;
}

void QuicSession::endDatagramQueue(int64_t stream_id, EndedQuicConsumer& ended) {
    std::lock_guard<std::mutex> lg(datagram_mutex_);
    auto it = datagram_qqueues_.find(stream_id);
    if (it == datagram_qqueues_.end()) {
        return;
    }
    pushDatagramEnd(*it->second.dq);
    assert(!ended.queue);
    ended.queue = endDatagramRegistration(it->second);
    datagram_qqueues_.erase(it);
}

void QuicSession::noteDatagramsDropped(int64_t stream_id, size_t count) {
    {
        std::lock_guard<std::mutex> lg(datagram_mutex_);
        const bool logged = dropped_datagrams_;
        dropped_datagrams_ += count;
        if (logged) {
            return;
        }
    }
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "QUIC: session %lld: a datagram for stream %lld was dropped, as those "
        "received before were not read; others that are dropped on this connection are not logged",
        (long long)session_id_, (long long)stream_id);
}

void QuicSession::registerDatagramQueue(int64_t stream_id, Queue* queue) {
    if (!queue) {
        unregisterDatagramQueue(stream_id);
        return;
    }

    // Contract: caller transfers the Queue reference (matches registerQuicConnectStreamQueue precedent in
    // QC_Socket.qpp), also if an exception is thrown here; it is the registration's from the point where nothing can
    // fail, and released on unregister / the end of the stream / the close of the session.  Declared before the locks,
    // so that the Queue is released after them
    EndedQuicConsumer holder(mtx_);
    holder.queue = queue;
    // a Queue that is registered already is replaced
    EndedQuicConsumer earlier(mtx_);
    // the registration can end at once, see below
    EndedQuicConsumer ended(mtx_);
    // the data counts for the creator of the queue, also if it arrived before (qore#10483)
    QoreSandboxReceivedData received;

    // Drain any already-buffered datagrams from the internal deque into the
    // Queue so no frame is lost in the switch; order is preserved because the
    // deque is drained front-to-back while holding datagram_mutex_, and
    // recvDatagramCallback cannot observe the Queue until after we store the
    // pointer (same lock).  mtx_, which protects the state of the stream, is locked first.
    std::unique_lock<QuicSessionMutex> lock(mtx_);
    std::unique_lock<std::mutex> lg(datagram_mutex_);
#ifdef DEBUG
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicDatagramQueueLock);
#endif

    // forgets the Queues that have been read or deleted, also one that had the address of this one
    updateDatagramQueues();
    auto iit = datagram_queue_info_.find(queue);
    if (iit != datagram_queue_info_.end() && !iit->second.registrations && !iit->second.watch->exists()) {
        forgetDatagramQueue(iit);
        iit = datagram_queue_info_.end();
    }
    if (iit == datagram_queue_info_.end()) {
        DatagramQueue info;
        info.queue = queue;
        info.watch = std::make_shared<QuicDatagramQueueWatch>(queue);
        iit = datagram_queue_info_.emplace(queue, std::move(info)).first;
        try {
            qore_queue_ops(queue).addRoomListener(iit->second.watch);
        } catch (...) {
            datagram_queue_info_.erase(iit);
            throw;
        }
    }
    DatagramQueue& dq = iit->second;
    // an entry left without a registration if this throws is removed by updateDatagramQueues()
    DatagramRegistration& r = datagram_qqueues_[stream_id];
    // nothing fails from here on; counted first, so that the replacement of a registration of the same Queue does not
    // forget it
    ++dq.registrations;
    if (r.queue) {
        earlier.queue = endDatagramRegistration(r);
    }
    r = {queue, &dq};
    holder.queue = nullptr;

    // Backfill: push any already-buffered datagrams so the first Queue::get()
    // sees datagrams that arrived before registration.
    size_t dropped = 0;
    auto dit = datagram_queues_.find(stream_id);
    if (dit != datagram_queues_.end()) {
        // each datagram is taken out with its counts first, so that they agree if memory runs out
        auto& kept = dit->second;
        while (!kept.empty()) {
            std::vector<uint8_t> buf = std::move(kept.front());
            kept.pop_front();
            --kept_datagrams_;
            kept_datagram_bytes_ -= buf.size();
            bool pushed = false;
            try {
                pushed = pushDatagram(dq, buf.data(), buf.size());
            } catch (const std::bad_alloc&) {
            }
            if (!pushed) {
                ++dropped;
            }
        }
        datagram_queues_.erase(dit);
    }
    lg.unlock();
    // no more datagrams arrive for a stream that has ended, that the application has released, or whose session has
    // closed (on a client too): markClosed() sets closed_ before it locks datagram_mutex_, so either it finds this
    // registration or closed_ is seen here.  A connection that the peer closed is seen here, or, as mtx_ is held,
    // closes after this, and endDatagrams() finds the registration
    if (closed_.load(std::memory_order_acquire) || isClosed() || isServerStreamEndedLocked(stream_id)
            || cancelled_requests_.count(stream_id) || (is_server_ && released_open_streams_.count(stream_id))
            || (!is_server_ && application_releases_streams_ && datagramsEnded(stream_id))) {
        endDatagramQueue(stream_id, ended);
    }
    lock.unlock();
    // the Queue has a smaller maximum size, or a limit is reached
    if (dropped) {
        noteDatagramsDropped(stream_id, dropped);
    }
}

void QuicSession::unregisterDatagramQueue(int64_t stream_id) {
    // released after the lock
    EndedQuicConsumer ended(mtx_);
    ended.queue = takeDatagramRegistration(stream_id);
}

Queue* QuicSession::takeDatagramRegistration(int64_t stream_id) {
    std::lock_guard<std::mutex> lg(datagram_mutex_);
    auto it = datagram_qqueues_.find(stream_id);
    if (it == datagram_qqueues_.end()) {
        return nullptr;
    }
    Queue* queue = endDatagramRegistration(it->second);
    datagram_qqueues_.erase(it);
    return queue;
}

int QuicSession::submitDatagram(int64_t stream_id, const uint8_t* data, size_t len,
                                 ExceptionSink* xsink) {
    std::lock_guard<QuicSessionMutex> lock(mtx_);

    if (!conn_) {
        xsink->raiseException("QUIC-DATAGRAM-ERROR", "QUIC connection not initialized");
        return -1;
    }

    // RFC 9297: quarter-stream-ID = stream_id / 4; stream_id must be a multiple of 4
    if (stream_id < 0 || (stream_id & 3) != 0) {
        xsink->raiseException("QUIC-DATAGRAM-ERROR",
            "invalid stream_id " QLLD " for datagram: must be a non-negative multiple of 4",
            (int64)stream_id);
        return -1;
    }
    // nothing more is sent on a closed connection: a datagram would stay until the session ends
    if (closed_.load(std::memory_order_acquire) || isClosed()) {
        return sendOnClosedConnection(stream_id, xsink);
    }
    // nothing more is sent on a tunnel that this side cancelled, as for its data (sendStreamData())
    if (isCancelledServerTunnelLocked(stream_id)) {
        xsink->raiseException("QUIC-STREAM-CLOSED", "cannot send a datagram on stream " QLLD ": the stream is closed",
            (int64)stream_id);
        return -1;
    }

    // Check remote support
    const ngtcp2_transport_params* remote_params =
        ngtcp2_conn_get_remote_transport_params2(conn_);
    if (!remote_params || remote_params->max_datagram_frame_size == 0) {
        xsink->raiseException("QUIC-DATAGRAM-NOT-SUPPORTED",
            "remote peer does not support QUIC datagrams (max_datagram_frame_size=0)");
        return -1;
    }

    // Compute quarter-stream-ID (RFC 9297 §4)
    uint64_t quarter_stream_id = static_cast<uint64_t>(stream_id) / 4;
    size_t qsid_len = varIntLen(quarter_stream_id);

    // Check size: a datagram is not fragmented, so one that is larger than a packet can be is never sent
    size_t total_len = qsid_len + len;
    size_t max_len = getMaxDatagramSizeLocked(*remote_params);
    if (total_len > max_len) {
        xsink->raiseException("QUIC-DATAGRAM-SIZE-ERROR",
            "datagram payload (%zu bytes + %zu header = %zu total) exceeds the maximum of %zu bytes for a packet of "
            "this connection and the remote max_datagram_frame_size (%" PRIu64 ")",
            len, qsid_len, total_len, max_len, remote_params->max_datagram_frame_size);
        return -1;
    }

    // datagrams have no flow control: those that cannot be sent yet are limited
    size_t pending = pending_datagrams_.size() + large_datagrams_.size();
    if (pending >= QUIC_MAX_PENDING_DATAGRAMS
            || pending_datagram_bytes_ + total_len > QUIC_MAX_PENDING_DATAGRAM_BYTES) {
        xsink->raiseException("QUIC-DATAGRAM-BUFFER-FULL",
            "cannot send a datagram of %zu bytes on stream " QLLD ": %zu datagrams with %zu bytes wait to be sent on "
            "the connection (the limits are %zu datagrams and %zu bytes); the datagram was not sent",
            total_len, (int64)stream_id, pending, pending_datagram_bytes_,
            QUIC_MAX_PENDING_DATAGRAMS, QUIC_MAX_PENDING_DATAGRAM_BYTES);
        return -1;
    }

    // Build the framed datagram: quarter-stream-ID + payload
    std::vector<uint8_t> framed(total_len);
    encodeVarInt(framed.data(), quarter_stream_id);
    if (len > 0) {
        memcpy(framed.data() + qsid_len, data, len);
    }

    // Use monotonically increasing datagram IDs for tracking
    static std::atomic<uint64_t> next_dgram_id{1};
    uint64_t dgram_id = next_dgram_id.fetch_add(1, std::memory_order_relaxed);

    pending_datagrams_.emplace_back(dgram_id, std::move(framed));
    pending_datagram_bytes_ += total_len;
    pending_write_.store(true, std::memory_order_release);

    return 0;
}

BinaryNode* QuicSession::takeDatagram(int64_t stream_id, ExceptionSink* xsink) {
    std::vector<uint8_t> data;
    {
        std::lock_guard<std::mutex> lg(datagram_mutex_);
        auto it = datagram_queues_.find(stream_id);
        if (it == datagram_queues_.end() || it->second.empty()) {
            return nullptr;
        }
        data = std::move(it->second.front());
        it->second.pop_front();
        --kept_datagrams_;
        kept_datagram_bytes_ -= data.size();
        if (it->second.empty()) {
            datagram_queues_.erase(it);
        }
    }

    if (data.empty()) {
        return new BinaryNode();
    }
    void* buf = malloc(data.size());
    if (!buf) {
        xsink->raiseException("QUIC-DATAGRAM-ERROR", "memory allocation failed");
        return nullptr;
    }
    memcpy(buf, data.data(), data.size());
    return new BinaryNode(buf, data.size());
}

size_t QuicSession::getMaxDatagramSizeLocked(const ngtcp2_transport_params& remote_params) const {
    // no packet of the connection is larger; path MTU discovery probes only some sizes, so it can end below this
    size_t max_udp = static_cast<size_t>(std::min<uint64_t>(ngtcp2_conn_get_max_tx_udp_payload_size2(conn_),
        remote_params.max_udp_payload_size));
    size_t max_in_packet = max_udp > QUIC_DATAGRAM_PACKET_OVERHEAD ? max_udp - QUIC_DATAGRAM_PACKET_OVERHEAD : 0;
    // the peer's limit is for the frame with its type and length
    uint64_t max_frame = remote_params.max_datagram_frame_size;
    size_t max_in_frame = 0;
    if (max_frame > 1) {
        size_t header = 1 + varIntLen(max_frame);
        max_in_frame = max_frame > header ? static_cast<size_t>(max_frame - header) : 0;
    }
    return std::min(max_in_packet, max_in_frame);
}

bool QuicSession::datagramFitsPathLocked(size_t size) const {
    size_t max_udp = ngtcp2_conn_get_path_max_tx_udp_payload_size2(conn_);
    // the largest header of a 1-RTT packet, the frame's type and length, and the AEAD tag; ngtcp2 can use a shorter
    // packet number, but not for each packet
    size_t overhead = 1 + ngtcp2_conn_get_dcid2(conn_)->datalen + 4 + 1 + varIntLen(size) + 16;
    return size + overhead <= max_udp;
}

void QuicSession::setLargeDatagramsAsideLocked() {
    while (!pending_datagrams_.empty() && !datagramFitsPathLocked(pending_datagrams_.front().second.size())) {
        large_datagrams_.push_back(std::move(pending_datagrams_.front()));
        pending_datagrams_.pop_front();
        if (large_datagrams_.size() > QUIC_MAX_LARGE_DATAGRAMS) {
            assert(pending_datagram_bytes_ >= large_datagrams_.front().second.size());
            pending_datagram_bytes_ -= large_datagrams_.front().second.size();
            large_datagrams_.pop_front();
        }
    }
}

void QuicSession::restoreLargeDatagramsLocked() {
    // from the last one, so that the first one that waited is the first one again
    for (size_t i = large_datagrams_.size(); i; --i) {
        if (datagramFitsPathLocked(large_datagrams_[i - 1].second.size())) {
            pending_datagrams_.push_front(std::move(large_datagrams_[i - 1]));
            large_datagrams_.erase(large_datagrams_.begin() + (i - 1));
        }
    }
}

size_t QuicSession::getMaxDatagramPayloadSize(int64_t stream_id) const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return 0;
    }

    const ngtcp2_transport_params* remote_params =
        ngtcp2_conn_get_remote_transport_params2(conn_);
    if (!remote_params || remote_params->max_datagram_frame_size == 0) {
        return 0;
    }

    // Subtract quarter-stream-ID encoding overhead
    uint64_t quarter_stream_id = static_cast<uint64_t>(stream_id) / 4;
    size_t qsid_len = varIntLen(quarter_stream_id);
    size_t effective_max = getMaxDatagramSizeLocked(*remote_params);
    return effective_max > qsid_len ? effective_max - qsid_len : 0;
}

bool QuicSession::isDatagramSupported() const {
    std::lock_guard<QuicSessionMutex> lock(mtx_);
    if (!conn_) {
        return false;
    }
    const ngtcp2_transport_params* remote_params =
        ngtcp2_conn_get_remote_transport_params2(conn_);
    return remote_params && remote_params->max_datagram_frame_size > 0;
}
