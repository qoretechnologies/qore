/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpClientConnectionManagerBase.cpp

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
#include "qore/intern/QoreLibIntern.h"
#include <qore/HttpClientConnectionManager.h>
#include <qore/QoreAbstractLoggerInterface.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/QoreFuture.h>
#include <qore/QoreSSLCertificate.h>
#include <qore/QoreSSLPrivateKey.h>
#include "qore/intern/QoreHttp1ClientConnection.h"
#include "qore/intern/QC_SSLTrustStore.h"
#include "qore/intern/QoreHttp2ClientConnection.h"
#include "qore/intern/QoreHttp3ClientConnection.h"
#include "qore/intern/NegotiatingConnectionPollOp.h"
#include "qore/intern/QC_FutureImpl.h"
#include "qore/intern/QC_Future.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/HttpClientConnectionManagerTestHooks.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include "qore/intern/HttpClientDrainDebug.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreHttpManagerSysEnvOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_url_authority.h"

#ifdef DEBUG
std::atomic<void (*)(HttpClientConnectionBase*)> qore_http_manager_new_connection_hook{nullptr};
std::atomic<void (*)(HttpClientConnectionManagerBase*)> qore_http_manager_pool_miss_hook{nullptr};
std::atomic<void (*)(HttpClientConnectionBase*, bool)> qore_http_manager_pool_hit_wait_hook{nullptr};
std::atomic<void (*)(HttpClientConnectionManagerBase*, int64_t)> qore_http_manager_create_wait_hook{nullptr};
std::atomic<int> qore_http_manager_create_wait_grace_ms{-1};
#endif

//! Raises the error of a new connection that closed before its first request, as its connect failed
static void raise_new_connection_error(HttpClientConnectionBase* conn, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> err(conn->getReferencedErrorInfo(), xsink);
    if (*xsink) {
        return;
    }
    // note: the values can be held in inline short string storage, which has no QoreStringNode; the helpers must stay
    // in scope while the char pointers are used
    QoreStringDataHelper ev(err ? err->getKeyValue("err") : QoreValue());
    QoreStringDataHelper dv(err ? err->getKeyValue("desc") : QoreValue());
    // the argument of the error is kept, for example the TLS alert that refuses the client's certificate (qore#9096)
    xsink->raiseExceptionArg(ev ? ev.c_str() : "HTTPCLIENT-CONNECT-ERROR",
        err ? err->getKeyValue("arg").refSelf() : QoreValue(), "%s",
        dv ? dv.c_str() : "the new connection closed before its first request could be sent");
}

// ============================================================
// Construction / destruction
// ============================================================

HttpClientConnectionManagerBase::HttpClientConnectionManagerBase(const Options& opts,
        ExceptionSink* xsink)
    : opts_(opts) {
    // A pending operation can keep its manager alive after the client has been released.
    if (opts_.client_cert) {
        opts_.client_cert->ref();
    }
    if (opts_.client_key) {
        opts_.client_key->ref();
    }
    if (opts_.ssl_trust_store) {
        opts_.ssl_trust_store->ref();
    }
    // Validate options
    if (opts_.max_connections_per_host < 0) {
        xsink->raiseException("HTTPCLIENT-OPTION-ERROR",
            "max_connections_per_host must be >= 0 (0 = unlimited), got %d",
            opts_.max_connections_per_host);
        return;
    }
    if (opts_.max_streams_per_connection < 0) {
        xsink->raiseException("HTTPCLIENT-OPTION-ERROR",
            "max_streams_per_connection must be >= 0 (0 = unlimited), got %d",
            opts_.max_streams_per_connection);
        return;
    }

    // Parse proxy URL if provided.  Format: [scheme://]host[:port][/path][?query][#fragment], where the host is
    // a host name, an IPv4 address or an IPv6 address literal in brackets, and the port is a decimal number from 1
    // to 65535.  User information ("user:pass@") is not supported: the proxy credentials are given separately in
    // Options::proxy_authorization (qore#8674)
    if (!opts_.proxy_url.empty()) {
        // the URL is parsed as a C string, which would be cut at a NUL character, so that the text before a NUL
        // character in the host gave the proxy; a URL with a NUL character is refused, as parse_url() refuses it, and
        // the message gives no text of the URL, which can contain the password for the proxy (qore#8674)
        if (q_check_secret_no_nul(opts_.proxy_url.data(), opts_.proxy_url.size(), "proxy URL", "proxy URLs",
                "HTTPCLIENT-OPTION-ERROR", xsink)) {
            return;
        }
        const char* url = opts_.proxy_url.c_str();
        // the rules of the strict URL reading follow the URL parse mode of the code that creates the manager, as for
        // parse_url(): they refuse the URL in UrlParseMode::Strict, are reported in UrlParseMode::Warn, and are not
        // applied in UrlParseMode::Compat (qore#8827)
        int url_mode = qore_get_url_parse_mode();
        // the warning for a rule of the strict reading in UrlParseMode::Warn, reported once the URL is parsed
        std::string strict_warning;
        // strict: the text before the first "://" outside the fragment must be a valid scheme, with the rule of
        // parse_url(): that text can contain the password for the proxy, and the URL is refused with a fixed message
        // that gives no text of it, as parse_url() refuses it, and not read as a URL without a scheme, which would
        // connect without TLS to the host after the "://" (qore#8674, qore#8959); otherwise the URL is read as one
        // without a scheme, as before
        if (url_mode != QORE_URL_PARSE_COMPAT && q_url_has_invalid_scheme(opts_.proxy_url)) {
            if (url_mode == QORE_URL_PARSE_STRICT) {
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL cannot be parsed: %s",
                    q_url_invalid_scheme_text);
                return;
            }
            strict_warning = std::string("the proxy URL cannot be parsed: ") + q_url_invalid_scheme_text;
        }
        size_t scheme_len = q_url_scheme_end(opts_.proxy_url);
        const char* scheme_end = scheme_len ? url + scheme_len - 3 : nullptr;
        bool ssl = false;
        const char* host_start;
        if (scheme_end) {
            // a scheme is case-insensitive (RFC 3986 section 3.1)
            std::string scheme(url, scheme_end - url);
            if (!qore_ascii_strcasecmp(scheme.c_str(), "https")) {
                ssl = true;
            } else if (qore_ascii_strcasecmp(scheme.c_str(), "http")) {
                // the proxy URL is not given in errors, since it can contain the password for the proxy; the scheme
                // has only scheme characters and comes before the authority, so it cannot hold the password, and it
                // is the only text of the URL given in an error, and only when it is short
                if (scheme.size() <= 16) {
                    xsink->raiseException("HTTPCLIENT-OPTION-ERROR",
                        "invalid proxy URL scheme '%s'; must be http or https", scheme.c_str());
                } else {
                    xsink->raiseException("HTTPCLIENT-OPTION-ERROR",
                        "invalid proxy URL scheme; must be http or https");
                }
                return;
            }
            host_start = scheme_end + 3;
        } else {
            host_start = url;
        }

        // the authority ends at the first '/', '?' or '#' (RFC 3986 section 3.2); the path, the query and the
        // fragment are not used for a proxy connection, and an '@' or a ':' in them is not part of the authority
        std::string hostport(host_start, strcspn(host_start, "/?#"));
        if (hostport.empty()) {
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL has no host");
            return;
        }
        // user information, also an empty one ("http://@host"), would otherwise be taken as part of the host; the
        // proxy credentials are given separately (qore#8674)
        if (hostport.find('@') != std::string::npos) {
            // the proxy URL is not given in errors, since it can contain the password for the proxy
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL has user information, which is not "
                "supported; the proxy credentials are given separately");
            return;
        }
        // when the authority ends at a raw '/', '?' or '#' before the '@' that release 2.2.1 took for the end of the
        // user information, a user name and a password that looks like a port before it would be read as the host and
        // the port, where it read another host; such a URL is refused with the rule of parse_url() and the same fixed
        // message, which gives no text of the URL, so that the parsers cannot read it differently; a URL in which
        // release 2.2.1 read no user information, as it ended the authority at the same '?' or '/' ("user:1234?x@y"
        // or "host:3128?u=a@b"), is read with the host and the port before it, as parse_url() and RFC 3986 read it;
        // parse_url() reads user information only in the authority that is checked here, and a URL in which it reads
        // any is refused, so that a change of either parser cannot make them read a URL differently (qore#8827)
        // (this is a rule of the strict reading: see url_mode above)
        // in every mode, a URL that parse_url() refuses in the compatibility reading for its ambiguous authority (the
        // text before its path gives another host, port or user information than that reading) is refused with the
        // same message (qore#9640)
        if (q_url_compat_refuses_text_authority(opts_.proxy_url)) {
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL %s", q_url_ambiguous_authority_text);
            return;
        }
        if (url_mode != QORE_URL_PARSE_COMPAT
                && (q_url_authority_is_ambiguous(opts_.proxy_url, (host_start - url) + hostport.size())
                    || q_url_parser_reads_user_info(opts_.proxy_url))) {
            if (url_mode == QORE_URL_PARSE_STRICT) {
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL %s", q_url_ambiguous_authority_text);
                return;
            }
            if (strict_warning.empty()) {
                strict_warning = std::string("the proxy URL ") + q_url_ambiguous_authority_text;
            }
        }

        // Split host:port; an IPv6 address literal is given in brackets: "[::1]:3128" (RFC 3986 section 3.2.2), and
        // the host is kept without them (qore#8645)
        std::string proxy_host;
        int proxy_port = ssl ? 443 : 80;
        std::string port_str;
        bool has_port = false;
        if (hostport[0] == '[') {
            size_t close = hostport.find(']');
            if (close == std::string::npos || close == 1
                    || (close + 1 < hostport.size() && hostport[close + 1] != ':')) {
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "invalid IPv6 address literal in the proxy URL");
                return;
            }
            // the address must be an IPv6 address; a zone after the first '%' is kept in the host after a single '%'
            // ("fe80::1%eth0"): after the RFC 6874 delimiter "%25" it is percent-decoded ("[fe80::1%25eth0]"),
            // otherwise it is taken verbatim ("[fe80::1%eth0]"), and it must be one or more unreserved characters,
            // with the function that parse_url() uses, so that the parsers read the host alike (qore#8674,
            // qore#8827, qore#8789)
            switch (q_url_parse_ip_literal(hostport.data() + 1, close - 1, &proxy_host)) {
                case QoreUrlIpLiteral::Ok:
                    break;
                case QoreUrlIpLiteral::InvalidZone:
                    xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "invalid IPv6 address literal in the proxy URL: "
                        "a zone must not be empty and must have only unreserved characters (letters, digits, '-', "
                        "'.', '_' and '~'), which can be percent-encoded after the RFC 6874 delimiter \"%%25\"");
                    return;
                default:
                    xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "invalid IPv6 address literal in the proxy URL");
                    return;
            }
            if (close + 1 < hostport.size()) {
                port_str = hostport.substr(close + 2);
                has_port = true;
            }
        } else {
            size_t colon = hostport.find(':');
            // an IPv6 address literal without brackets cannot be told from a host and a port, nor a scheme without
            // "//" ("http:host:80") from a host (qore#8674)
            if (colon != std::string::npos && hostport.find(':', colon + 1) != std::string::npos) {
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL authority has more than one colon; "
                    "a scheme must be followed by \"//\", and an IPv6 address literal must be enclosed in brackets");
                return;
            }
            if (colon != std::string::npos) {
                proxy_host = hostport.substr(0, colon);
                port_str = hostport.substr(colon + 1);
                has_port = true;
            } else {
                proxy_host = hostport;
            }
        }
        if (proxy_host.empty()) {
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL has no host");
            return;
        }
        // refuse raw '\' or ASCII control characters in the proxy host, matching parse_url() (qore#9545)
        if (q_url_has_invalid_authority_char(proxy_host.data(), proxy_host.size())) {
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL %s", q_url_invalid_host_text);
            return;
        }
        // the host of a URL that names a UNIX domain socket must be the path of a socket, with the rule of parse_url()
        if (!qore_ascii_strncasecmp(proxy_host.c_str(), "socket=", 7)) {
            QoreString socket_host;
            socket_host.concatDecodeUrl(proxy_host.c_str() + 7);
            if (!q_url_socket_host_is_valid(socket_host.c_str(), socket_host.size(), has_port)) {
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL %s", q_url_invalid_socket_host_text);
                return;
            }
        }
        if (has_port) {
            // the whole port is a decimal number from 1 to 65535: std::stoi() took a number at the start of the text
            // and ignored the rest ("3128abc", "[::1]:31:28" gave 31), and took a sign, leading white space and a
            // number too large for a port (qore#8705, qore#8674, qore#8710)
            proxy_port = qore_parse_url_port(port_str.data(), port_str.size());
            if (proxy_port <= 0) {
                // the port text is not given: a raw '/', '?' or '#' in a password ends the authority, and then the
                // "port" is the start of the password (qore#8674)
                xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the proxy URL has an invalid port; a port is a "
                    "decimal number from 1 to 65535");
                return;
            }
        }

        if (!strict_warning.empty()) {
            // the origin of the proxy as it is read here, without any part that can hold a password that another
            // reading finds (the port can be the start of a password that release 2.2.1 read)
            q_url_report_parse_warning("URL-STRICT-REFUSED", strict_warning,
                q_url_warning_origin(opts_.proxy_url, ssl ? "https" : "http", proxy_host, proxy_port, {}), url);
        }

        proxy_info_.reset(new ProxyInfo{std::move(proxy_host), proxy_port, ssl});
    }
}

HttpClientConnectionManagerBase::~HttpClientConnectionManagerBase() {
    // Lifetime contract (section 7.3): drain the pool, null every
    // connection's manager back-pointer, then close + deref.  This is
    // done by closeAll(), which the destructor calls explicitly so the
    // base destructor only frees the pool member containers (already
    // empty by that point).
    ExceptionSink xsink;
    closeAll(&xsink);
    xsink.clear();
    if (opts_.client_cert) {
        opts_.client_cert->deref();
    }
    if (opts_.client_key) {
        opts_.client_key->deref();
    }
    if (opts_.ssl_trust_store) {
        opts_.ssl_trust_store->deref();
    }
    // a connection whose back-pointer is still set can call onConnectionClosed() on this manager after it has been
    // destroyed: every connection that the manager releases has its back-pointer cleared first
    assert(!attached_connections_.load(std::memory_order_acquire));
}

// ============================================================
// Pool key + helpers
// ============================================================

std::string qore_http_manager_ops::poolKeyImpl(HttpClientConnectionManagerBase* b, const char* host, int port, bool ssl) {
    std::string key;
    // a host name is the same in every letter case, as in the comparison of two origins (see is_same_origin(); RFC 3986
    // section 3.2.2, qore#9677); the path of a UNIX domain socket, which has a '/' in place of a host name, is not
    auto add = [&key](bool https, const char* h, int p) {
        key += https ? "https://" : "http://";
        const bool path = strchr(h, '/');
        for (; *h; ++h) {
            key += path || *h < 'A' || *h > 'Z' ? *h : static_cast<char>(*h - 'A' + 'a');
        }
        key += ':';
        key += std::to_string(p);
    };
    if (b->proxy_info_) {
        // Proxied: include the proxy in the key so the same target
        // reached through different proxies gets distinct entries.
        add(b->proxy_info_->ssl, b->proxy_info_->host.c_str(), b->proxy_info_->port);
        key += '|';
    }
    add(ssl, host, port);
    return key;
}

// ============================================================
// acquireConnection
// ============================================================

struct HttpClientConnectionManagerBase::SandboxScan {
    //! the network sandbox of the calling code, or nullptr if it has none
    QoreSandboxManager* policy;
    //! the first denial of a live connection by the sandbox, if any
    ExceptionSink refused;
    //! true if @ref refused is a refusal of the sandbox, which counts when it is raised (see raise())
    bool refused_access = false;
    //! true if a live connection was skipped because the sandbox denies it or cannot decide on it
    bool skipped = false;
    //! true if the sandbox allows a live connection, also one without a free stream
    bool allowed = false;

    DLLLOCAL explicit SandboxScan(QoreSandboxManager* policy) : policy(policy) {
    }

    //! the denial is reported only if no connection can be opened instead; a new connection is checked by its connect
    DLLLOCAL ~SandboxScan() {
        refused.clear();
    }

    //! Clears the decisions for another scan
    DLLLOCAL void reset() {
        refused.clear();
        refused_access = false;
        skipped = false;
        allowed = false;
    }

    //! Raises the first denial
    DLLLOCAL void raise(ExceptionSink* xsink) {
        assert(refused);
        if (refused_access) {
            qore_count_access_refusal(QoreAccessKind::Network);
            refused_access = false;
        }
        xsink->assimilate(refused);
    }

    //! Returns true if the calling code may use the connection
    DLLLOCAL bool allows(HttpClientConnectionBase* conn) {
        if (!policy) {
            return true;
        }
        ExceptionSink xs;
        // another connection can be used, so nothing is refused yet
        QoreAccessProbe probe(xs);
        if (!qore_http_client_connection_base_ops(conn).checkSandboxUse(policy, &xs)) {
            allowed = true;
            return true;
        }
        skipped = true;
        if (xs && !refused) {
            refused.assimilate(xs);
            refused_access = probe.isRefused();
        } else {
            xs.clear();
        }
        return false;
    }
};

HttpClientConnectionBase* qore_http_manager_ops::findReusableLockedImpl(HttpClientConnectionManagerBase* b, const std::string& key, bool streaming_send, HttpClientConnectionManagerBase::SandboxScan& scan, bool check_age) {
    auto it = b->pool_.find(key);
    if (it == b->pool_.end()) {
        return nullptr;
    }

    // A connection is checked against the network sandbox of the code that opened it; it is handed to other code
    // only if that code's sandbox allows its destinations, as a new connection to them would be checked

    // a connection that has reached max_age is not reused: the checkout's slow path evicts it (evictDeadLocked()),
    // which applies the same condition, and then scans without the check; ages are measured on the monotonic clock
    // (#6150)
    int64_t max_age_us = check_age && b->opts_.max_age_ms > 0 ? (int64_t)b->opts_.max_age_ms * 1000LL : -1;
    int64_t now_us = max_age_us > 0 ? q_get_monotonic_us() : 0;
    auto too_old = [max_age_us, now_us](HttpClientConnectionBase* conn) -> bool {
        return max_age_us > 0 && conn->getActiveStreamCount() == 0 && (now_us - conn->getCreatedUs()) >= max_age_us;
    };

    // For NEGOTIATE managers the pool may hold a mix of H1 and H2
    // connections under the same (host, port) key.  H2 is nearly always
    // cheaper to reuse than H1 — a single H2 connection multiplexes up
    // to max_concurrent_streams requests concurrently, whereas an H1
    // connection serializes one request at a time.  A dual-pass search
    // prefers H2 when available, falling back to H1 otherwise.
    //
    // For fixed-protocol managers (H1, H2, H3) every pool entry has the
    // same protocol, so the first pass either matches every entry or
    // none — the second pass is a no-op.  The extra traversal is O(n)
    // per pool key with small constants and skipped entirely for
    // non-NEGOTIATE managers.
    if (b->opts_.protocol == HttpClientProtocol::NEGOTIATE) {
        // Pass 1: prefer H2.
        for (HttpClientConnectionBase* conn : it->second) {
            if (conn->isClosed() || conn->isDraining() || too_old(conn)) {
                continue;
            }
            if (conn->getProtocol() != HttpClientProtocol::H2) {
                continue;
            }
            if (!scan.allows(conn)) {
                continue;
            }
            if (conn->tryReserveStream(streaming_send)) {
                return conn;
            }
        }
        // Pass 2: any live H1 (or other) connection.
        for (HttpClientConnectionBase* conn : it->second) {
            if (conn->isClosed() || conn->isDraining() || too_old(conn)) {
                continue;
            }
            if (conn->getProtocol() == HttpClientProtocol::H2) {
                continue;  // already tried above
            }
            if (conn->getProtocol() == HttpClientProtocol::NEGOTIATE) {
                // An asynchronously-acquired connection whose ALPN is still in
                // flight, or which is ready but not yet morphed into its
                // concrete form by finalizeAsyncConnection().  It cannot carry
                // a request in this state.
                continue;
            }
            if (!scan.allows(conn)) {
                continue;
            }
            if (conn->tryReserveStream(streaming_send)) {
                return conn;
            }
        }
        return nullptr;
    }

    // Fixed-protocol manager: single pass, insertion order.
    for (HttpClientConnectionBase* conn : it->second) {
        if (conn->isClosed() || conn->isDraining() || too_old(conn)) {
            continue;
        }
        if (conn->getProtocol() == HttpClientProtocol::NEGOTIATE) {
            // An asynchronously-acquired proxy H2 tunnel whose ALPN is still in flight or not yet finalized
            // by finalizeAsyncConnection() cannot carry a request yet (qore#9703).
            continue;
        }
        if (!scan.allows(conn)) {
            continue;
        }
        if (conn->tryReserveStream(streaming_send)) {
            return conn;
        }
    }
    return nullptr;
}

void qore_http_manager_ops::evictDeadLockedImpl(HttpClientConnectionManagerBase* b, const std::string& key, std::vector<HttpClientConnectionBase*>* out_to_close, std::vector<HttpClientConnectionBase*>* out_to_deref) {
    auto it = b->pool_.find(key);
    if (it == b->pool_.end()) {
        return;
    }
    auto& conns = it->second;

    // Compute the max-age cutoff once.  Skipped entirely if max_age_ms == 0
    // (default).
    int64_t max_age_us = b->opts_.max_age_ms > 0
        ? (int64_t)b->opts_.max_age_ms * 1000LL : -1;
    int64_t now_us = 0;
    if (max_age_us > 0) {
        // the creation times of the connections are on the monotonic clock (#6150)
        now_us = q_get_monotonic_us();
    }

    auto write_it = conns.begin();
    for (auto read_it = conns.begin(); read_it != conns.end(); ++read_it) {
        HttpClientConnectionBase* conn = *read_it;
        if (conn->isClosed()) {
            // Transfer the pool ref to the caller so destruction never runs
            // under pool_lock_.  A destructor can cancel controller work and
            // must be allowed to wait without blocking all pool operations.
            out_to_deref->push_back(conn);
            continue;
        }
        // Born-at TTL (max_age) check.  Gated on getActiveStreamCount() == 0
        // — never evict a connection currently serving requests; the next
        // checkout after the streams complete will catch it.  The conn
        // is not yet closed; transfer our pool ref to out_to_close so the
        // caller can close+deref after pool_lock_ drops (closeConnection
        // is unsafe under pool_lock_, see acquireConnectionImpl shutdown
        // branch ~line 360 for the established pattern).
        // nor one with a stream reserved by a checkout that has not submitted on it yet (#6165).  The reservations
        // are read first: a reservation is taken under pool_lock_ (held here for writing), so none appears after
        // the read, and a submit counts its active stream before it releases its reservation, so a reservation that
        // was released before the read shows in the active count read after it
        // nor one that is held: a client is pinned to it with HTTPClient::setPersistent() (qore#9677)
        if (max_age_us > 0
                && qore_http_client_connection_base_ops(conn).isIdle()
                && (now_us - conn->getCreatedUs()) >= max_age_us
                && !qore_http_client_connection_base_ops(conn).isIdleCloseHeld()) {
            out_to_close->push_back(conn);
            continue;
        }
        *write_it++ = conn;
    }
    conns.erase(write_it, conns.end());
    if (conns.empty()) {
        b->pool_.erase(it);
    }
}

void qore_http_manager_ops::raisePinnedClosed(ExceptionSink* xsink) {
    xsink->raiseException("PERSISTENCE-ERROR", "the current connection has been temporarily marked as persistent, "
        "but has been disconnected");
}

HttpClientConnectionBase* qore_http_manager_ops::pinConnectionImpl(HttpClientConnectionManagerBase* b, const char* host, int port, bool ssl, ExceptionSink* xsink) {
    std::string key = qore_http_manager_ops(b).poolKey(host, port, ssl);
    // the network sandbox of the calling code, which the connection must be allowed by
    SimpleRefHolder<QoreSandboxManager> policy(qore_socket_ref_policy_sandbox_manager());
    HttpClientConnectionManagerBase::SandboxScan scan(*policy);

    std::shared_lock<std::shared_mutex> rl(b->pool_lock_);
    if (b->shutdown_) {
        return nullptr;
    }
    auto it = b->pool_.find(key);
    if (it == b->pool_.end()) {
        return nullptr;
    }
    // HTTP/2 first, as a request without a pinned connection prefers it (see findReusableLockedImpl()), and an idle
    // connection before one in use
    for (bool h2 : {true, false}) {
        for (bool idle : {true, false}) {
            for (HttpClientConnectionBase* conn : it->second) {
                // a connection that is still being made or negotiated is not established: it cannot be pinned
                if ((conn->getProtocol() == HttpClientProtocol::H2) != h2
                        || conn->getProtocol() == HttpClientProtocol::NEGOTIATE
                        || !conn->isReady() || conn->isInvalidated()
                        || (idle && !qore_http_client_connection_base_ops(conn).isIdle())
                        || !scan.allows(conn)) {
                    continue;
                }
                // a retirement of the manager shuts it down with the pool locked for writing before it releases the
                // holds of its connections, so it sees a hold that is set here
                if (qore_http_client_connection_base_ops(conn).tryHoldIdleClose()) {
                    conn->ref();
                    return conn;
                }
            }
        }
    }
    if (scan.refused) {
        scan.raise(xsink);
    }
    return nullptr;
}

HttpClientConnectionBase* qore_http_manager_ops::acquirePinnedImpl(HttpClientConnectionManagerBase* b, HttpClientConnectionBase* pinned, const char* host, int port, bool ssl, bool streaming_send, ExceptionSink* xsink) {
    assert(pinned);
    std::string key = qore_http_manager_ops(b).poolKey(host, port, ssl);
    // the network sandbox of the calling code, which every connection handed to it must be allowed by
    SimpleRefHolder<QoreSandboxManager> policy(qore_socket_ref_policy_sandbox_manager());
    HttpClientConnectionManagerBase::SandboxScan scan(*policy);
    bool acquired = false;
    {
        std::shared_lock<std::shared_mutex> rl(b->pool_lock_);
        auto it = b->pool_.find(key);
        // a connection of another manager or for another target is not in the pool for the key
        if (!b->shutdown_ && it != b->pool_.end()
                && std::find(it->second.begin(), it->second.end(), pinned) != it->second.end()
                && !pinned->isClosed() && !pinned->isDraining() && !pinned->isInvalidated()) {
            if (!scan.allows(pinned)) {
                if (scan.refused) {
                    scan.raise(xsink);
                } else {
                    qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                        "the network sandbox of the calling code cannot "
                        "use the connection that the client is bound to with HTTPClient::setPersistent()");
                }
                return nullptr;
            }
            if (pinned->tryReserveStream(streaming_send)) {
                pinned->ref();
                acquired = true;
            } else if (!pinned->isClosed() && !pinned->isDraining()) {
                // it is in use; otherwise it was refused as it has started to close
                xsink->raiseException("PERSISTENCE-ERROR", "the connection that the client is bound to with "
                    "HTTPClient::setPersistent() is in use by another request, and no other connection can be used");
                return nullptr;
            }
        }
    }
    if (acquired) {
#ifdef DEBUG
        // tests hold the acquire here, after the pool lock is released, to close the connection before the submit
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Acquired);
#endif
        return pinned;
    }
    raisePinnedClosed(xsink);
    return nullptr;
}

void qore_http_manager_ops::closeAndDerefAfterLockDropImpl(HttpClientConnectionManagerBase* b, HttpClientConnectionBase* conn) {
    if (!conn) {
        return;
    }
    // Mirror the shutdown branch's close+deref pattern (~line 360).
    // setManager(nullptr) prevents onClosedHook from re-entering this
    // manager's pool during the close.
    conn->setManager(nullptr);
    ExceptionSink xs;
    conn->closeConnection(&xs);
    conn->deref(&xs);
    xs.clear();
}

void qore_http_manager_ops::detachAndDerefImpl(HttpClientConnectionManagerBase* b, HttpClientConnectionBase* conn, ExceptionSink* xsink) {
    if (!conn) {
        return;
    }
    // setManager(nullptr) waits for a close notification that is already running; one that has not started yet
    // finds no manager
    conn->setManager(nullptr);
    conn->deref(xsink);
}

namespace {

// The public virtual acquire methods have no timing argument. Pass the connect flag through the synchronous
// call without changing their ABI or sharing state between requests on the same manager. A nested request
// gets its own scope, and the base acquire takes the flag before entering any pool or protocol callbacks.
struct HttpAcquireTiming {
    static thread_local HttpAcquireTiming* current;
    HttpAcquireTiming* previous = current;
    HttpClientConnectionManagerBase* manager;
    ExceptionSink* xsink;
    bool streaming_send;
    bool did_connect = false;

    HttpAcquireTiming(HttpClientConnectionManagerBase* manager, ExceptionSink* xsink, bool streaming_send, bool timed)
            : manager(manager), xsink(xsink), streaming_send(streaming_send) {
        // An untimed nested request must also hide the outer request's flag.
        current = timed ? this : nullptr;
    }

    ~HttpAcquireTiming() {
        current = previous;
    }

    static bool* take(HttpClientConnectionManagerBase* manager, ExceptionSink* xsink, bool streaming_send) {
        if (!current || current->manager != manager || current->xsink != xsink
                || current->streaming_send != streaming_send) {
            return nullptr;
        }
        bool* flag = &current->did_connect;
        current = nullptr;
        return flag;
    }
};

thread_local HttpAcquireTiming* HttpAcquireTiming::current = nullptr;

}

HttpClientConnectionBase* HttpClientConnectionManagerBase::acquireConnectionRef(
        const char* scheme, const char* host, int port, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionManagerBase", "acquireConnection", xsink);
    if (*xsink) {
        return nullptr;
    }
    return qore_http_manager_ops(this).acquireConnectionChecked(scheme, host, port, /*wait_for_ready=*/true,
        /*streaming_send=*/false, xsink, HttpAcquireTiming::take(this, xsink, false));
}

HttpClientConnectionBase* HttpClientConnectionManagerBase::acquireConnectionForStreamingSendRef(
        const char* scheme, const char* host, int port, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionManagerBase",
        "acquireConnectionForStreamingSend", xsink);
    if (*xsink) {
        return nullptr;
    }
    return qore_http_manager_ops(this).acquireConnectionChecked(scheme, host, port, /*wait_for_ready=*/true,
        /*streaming_send=*/true, xsink, HttpAcquireTiming::take(this, xsink, true));
}

HttpClientConnectionBase* HttpClientConnectionManagerBase::acquireConnectionAsyncRef(
        const char* scheme, const char* host, int port, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionManagerBase", "acquireConnectionAsync", xsink);
    if (*xsink) {
        return nullptr;
    }
    return qore_http_manager_ops(this).acquireConnectionChecked(scheme, host, port, /*wait_for_ready=*/false, /*streaming_send=*/false, xsink);
}

HttpClientConnectionBase* qore_http_manager_ops::acquireConnectionCheckedImpl(HttpClientConnectionManagerBase* b, const char* scheme, const char* host, int port, bool wait_for_ready, bool streaming_send, ExceptionSink* xsink, bool* did_connect) {
    HttpClientConnectionBase* conn = qore_http_manager_ops(b).acquireConnectionImpl(scheme, host, port, wait_for_ready, streaming_send, xsink, did_connect);
    // a connection is returned only without an exception, so that a caller that checks for either does not leak its
    // reference and the stream slot reserved for it (with the streaming-send slot, for a streaming-send acquire)
    if (conn && *xsink) {
        // the reservation taken for the caller, which gets no connection, is released here, once (qore#7309)
        conn->releaseStreamReservation(streaming_send);
        ExceptionSink rel_xsink;
        conn->deref(&rel_xsink);
        rel_xsink.clear();
        return nullptr;
    }
    return conn;
}

HttpClientConnectionBase* qore_http_manager_ops::acquireConnectionRefForSinkImpl(HttpClientConnectionManagerBase* b, const char* scheme, const char* host, int port, bool streaming_send, HttpClientEventSink* event_sink, ExceptionSink* xsink) {
    bool timed = event_sink && event_sink->hasOperationWarning();
    int64_t start_us = timed ? q_get_monotonic_us() : 0;
    HttpAcquireTiming timing(b, xsink, streaming_send, timed);
    HttpClientConnectionBase* conn = streaming_send
        ? b->acquireConnectionForStreamingSendRef(scheme, host, port, xsink)
        : b->acquireConnectionRef(scheme, host, port, xsink);
    if (timing.did_connect) {
        int64_t dt = q_get_monotonic_us() - start_us;
        event_sink->recordOperationWarning("connect", dt > 0 ? dt : 0);
    }
    return conn;
}

HttpClientConnectionBase* qore_http_manager_ops::acquireConnectionImplImpl(HttpClientConnectionManagerBase* b, const char* scheme, const char* host, int port, bool wait_for_ready, bool streaming_send, ExceptionSink* xsink, bool* did_connect) {
    // All three protocols (H1, H2, H3) are supported as of Phase P5.

#ifdef DEBUG
    // tests hold a request here, after it took its manager and before the manager's state is checked, to retire the
    // manager under it (qore#7741)
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::AcquireStart, nullptr);
#endif

    // Drain close notifications on this application thread.  The I/O-thread
    // callback only queues notifications and never waits for pool_lock_.
    qore_http_manager_ops(b).processClosedConnections(xsink);

    bool ssl_required = (strcmp(scheme, "https") == 0);

    std::string key = qore_http_manager_ops(b).poolKey(host, port, ssl_required);

    // the number of pooled connections of the key; called with pool_lock_ held for writing
    auto pool_count_locked = [b, &key]() -> int {
        auto it = b->pool_.find(key);
        return it == b->pool_.end() ? 0 : (int)it->second.size();
    };

    // creating_ was a std::unordered_set<std::string> in the public header; its type changed in the module API 2.4
    // (qore#8364) with the size and alignment of the member unchanged, so that the layout of the class does not
    // change; a change of either must be a decision about the module API (design/module-api-version.md)
    static_assert(sizeof(b->creating_) == sizeof(std::unordered_set<std::string>)
        && alignof(decltype(b->creating_)) == alignof(std::unordered_set<std::string>),
        "the layout of HttpClientConnectionManagerBase::creating_ is part of the module API");

    // the network sandbox of the calling code, which every pooled connection handed to it must be allowed by
    SimpleRefHolder<QoreSandboxManager> policy(qore_socket_ref_policy_sandbox_manager());

    // A connection taken from the pool is handed to a synchronous caller under the contract of a new connection (see
    // createConnection()): it is ready, or the caller gets its connect error or the timeout.  A connection that an
    // asynchronous acquisition created is pooled while it is still connecting, and another caller can reserve a
    // stream of it.  The wait runs without the pool lock and the creation of the key, so that it holds no other
    // acquisition; an asynchronous caller gets the connection as it is and waits for it without blocking (qore#8278).
    auto pool_hit = [b, host, port, wait_for_ready, streaming_send, xsink, did_connect](HttpClientConnectionBase* conn,
            bool recheck) -> HttpClientConnectionBase* {
        // a connection that was ready once is not waited for: one that has closed since then is reported by the
        // submit of the request, as before
        if (!wait_for_ready || conn->wasReady()) {
            return conn;
        }
        if (did_connect) {
            *did_connect = true;
        }
#ifdef DEBUG
        if (void (*hook)(HttpClientConnectionBase*, bool) = qore_http_manager_pool_hit_wait_hook.load()) {
            hook(conn, recheck);
        }
        // tests are told here that the acquisition waits for the connection, or hold it here
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::PoolHitWait);
#endif
        // the connection enforces connect_timeout itself and reports its own error, so this wait is only a backstop,
        // as for a new connection
        bool ready = conn->waitForReadyOrError(b->getConnectWaitTimeoutMs(), xsink);
        if (ready && !*xsink) {
            return conn;
        }
        if (!*xsink) {
            xsink->raiseException("HTTPCLIENT-CONNECT-ERROR", "connection to %s:%d timed out after %d ms",
                qore_msg_host_text(host).c_str(), port, b->opts_.connect_timeout_ms);
        }
        // the caller gets no connection: the reservation taken for it (with the streaming-send slot, for a
        // streaming-send acquisition) and its reference are released here, once (qore#7309); the connection is not
        // closed, as other callers can hold reservations of it: one that has failed is closed already and leaves
        // the pool with its close notification
        conn->releaseStreamReservation(streaming_send);
        ExceptionSink rel_xsink;
        conn->deref(&rel_xsink);
        rel_xsink.clear();
        return nullptr;
    };

    // The creation slot of the pool key in creating_, taken by this acquisition with the guard's address as its
    // owner token.  The guard ends the slot (erases it and wakes the threads waiting for it) on every exit path, but
    // only while the slot is still its own: a waiter that took over the creation after its wait bound (step 2)
    // replaced the token, and closeAll() and retirement clear every slot; a guard whose slot is no longer its own
    // ends nothing, so that the creation of the current owner is not ended under it (qore#8364).  The address is a
    // unique token: no two guards that are alive at the same time have the same address.
    struct CreatingGuard {
        HttpClientConnectionManagerBase* mgr;
        const std::string& key;
        //! true while this acquisition has taken the slot (it can have been taken over since then)
        bool owned = false;

        ~CreatingGuard() {
            release();
        }

        //! ends the creation of the key now if the slot is still this guard's; later calls and the destructor do
        //! nothing
        void release() {
            if (!owned) {
                return;
            }
            owned = false;
            std::lock_guard<std::mutex> cl(mgr->create_lock_);
            auto i = mgr->creating_.find(key);
            if (i != mgr->creating_.end() && i->second == this) {
                mgr->creating_.erase(i);
                mgr->create_cond_.notify_all();
            }
        }
    };

    while (true) {
        // the sandbox's decisions on the pooled connections
        HttpClientConnectionManagerBase::SandboxScan scan(*policy);

        // 1. Read-lock pool scan for a reusable connection.
        HttpClientConnectionBase* live;
        {
            std::shared_lock<std::shared_mutex> rl(b->pool_lock_);
            if (b->shutdown_) {
                xsink->raiseException("HTTPCLIENT-SHUTDOWN",
                    "connection manager is shutting down");
                return nullptr;
            }
            live = qore_http_manager_ops(b).findReusableLocked(key, streaming_send, scan);
            // the caller's reference is taken while the pool holds the connection: a close of the client's
            // connections can release the pool's reference as soon as the lock is released (qore#6303)
            if (live) {
                live->ref();
            }
        }
        if (live) {
#ifdef DEBUG
            // tests hold the acquire here, after the pool lock is released, to close the client's connections
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::Acquired);
#endif
            return pool_hit(live, false);
        }

#ifdef DEBUG
        // tests add a connection to the pool here, after the scan found none, so that the recheck below finds it
        if (void (*hook)(HttpClientConnectionManagerBase*) = qore_http_manager_pool_miss_hook.load()) {
            hook(b);
        }
#endif

        // 2. No live connection — serialize creation per key.  The first
        // thread takes the key's creation slot in `creating_` with its
        // guard's address as the owner token; others wait on `create_cond_`
        // up to getConnectWaitTimeoutMs() (connect_timeout_ms +
        // ConnectWaitGraceMs when positive; covers the creator's connect wait,
        // not DNS; without a limit if negative; immediate takeover if
        // 0; qore#8335).  On timeout, the waiter takes over the slot
        // explicitly by replacing its owner token; the creator it replaced
        // then ends nothing when it completes (qore#8364).
        CreatingGuard cg{b, key};
        {
            std::unique_lock<std::mutex> cl(b->create_lock_);
            auto it = b->creating_.find(key);
            if (it != b->creating_.end()) {
                SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionManagerBase",
                    wait_for_ready ? "acquireConnection" : "acquireConnectionAsync", xsink);
                if (*xsink) {
                    return nullptr;
                }

                // the wait bound of the creation of the current owner: a waiter takes over only when the owner
                // that it sees has had the whole bound, which restarts when another waiter takes the creation over,
                // so that waiters behind one creator do not take over from each other in turn (qore#8364)
                auto start_bound = [b]() -> int64_t {
                    int64_t wait_ms = b->getConnectWaitTimeoutMs();
#ifdef DEBUG
                    if (wait_ms > 0) {
                        const int dbg_grace = qore_http_manager_create_wait_grace_ms.load(std::memory_order_relaxed);
                        if (dbg_grace >= 0) {
                            wait_ms = (int64_t)b->opts_.connect_timeout_ms + dbg_grace;
                        }
                    }
                    // tests are told here that the acquisition found the key taken and waits for its creation to
                    // end, or that it waits again for the owner that took the creation over, with create_lock_
                    // held: the hook takes no lock of the manager (qore#8307, qore#8335, qore#8364)
                    if (void (*hook)(HttpClientConnectionManagerBase*, int64_t)
                            = qore_http_manager_create_wait_hook.load()) {
                        hook(b, wait_ms);
                    }
#endif
                    return wait_ms;
                };
                int64_t wait_ms = start_bound();
#ifdef DEBUG
                // the hold point is armed only to report the wait (qore#8307)
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::CreateWait);
#endif
                bool no_limit = wait_ms < 0;
                std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                    + std::chrono::milliseconds(no_limit ? 0 : wait_ms);
                // the owner whose creation the bound runs for
                const void* owner = it->second;
                bool became_free = true;
                // the slot is ended only by its current owner (or cleared by closeAll() and retirement), so the
                // wait ends when the creation that the slot stands for has ended, not when a creator that was
                // taken over completes (qore#8364)
                while ((it = b->creating_.find(key)) != b->creating_.end()) {
                    if (it->second != owner) {
                        // another waiter took the creation over: its creation has the whole bound
                        owner = it->second;
                        wait_ms = start_bound();
                        no_limit = wait_ms < 0;
                        deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(no_limit ? 0 : wait_ms);
                    }
                    if (!no_limit && std::chrono::steady_clock::now() >= deadline) {
                        became_free = false;
                        break;
                    }
                    // the wait ends at once if the thread is cancelled or its program interrupted: it is registered
                    // for the cancellation wakeup, which notifies create_cond_ after holding create_lock_ (qore#8307);
                    // the caller has reserved nothing yet, and the lock is held again on every result
                    if (qore_cond_wait_cancellable(b->create_cond_, cl, no_limit ? nullptr : &deadline, xsink,
                            "waiting for another thread to create the HTTP client connection")
                            == QORE_COND_RESULT_INTERRUPTED) {
                        assert(*xsink);
                        return nullptr;
                    }
                }
                if (became_free) {
                    // Another thread finished creating — loop back and
                    // try the pool scan again (the guard owns nothing).
                    continue;
                }
                // Timeout — take over creation explicitly: the slot's owner becomes this thread, and the creator
                // that it replaces neither ends the slot nor wakes its waiters when it completes (qore#8364); the
                // other waiters are woken to start the bound of the new owner's creation
                it->second = &cg;
                b->create_cond_.notify_all();
            } else {
                b->creating_.emplace(key, &cg);
            }
            cg.owned = true;
        }

        // 3. Recheck pool under write lock + capacity check.  Another
        // thread may have added a usable connection between our scan
        // (step 1) and acquiring `creating_` (step 2).
        //
        // Max-age-expired connections collected by evictDeadLocked must be
        // closed AFTER pool_lock_ drops (closeConnection reaches into the
        // I/O thread and is unsafe under pool_lock_).  RAII guard drains
        // them on every exit path.
        std::vector<HttpClientConnectionBase*> max_age_evicted;
        std::vector<HttpClientConnectionBase*> closed_evicted;
        struct EvictionDrainGuard {
            HttpClientConnectionManagerBase* mgr;
            std::vector<HttpClientConnectionBase*>* to_close;
            std::vector<HttpClientConnectionBase*>* to_deref;
            ~EvictionDrainGuard() {
                drain();
            }
            //! releases the evicted connections now; later calls and the destructor do nothing
            void drain() {
                for (auto* c : *to_close) {
                    qore_http_manager_ops(mgr).closeAndDerefAfterLockDrop(c);
                }
                to_close->clear();
                ExceptionSink xs;
                // a connection is marked closed before its close notification is sent, so the notification of a
                // closed connection evicted here can still be to come
                for (auto* c : *to_deref) {
                    qore_http_manager_ops(mgr).detachAndDeref(c, &xs);
                    xs.clear();
                }
                to_deref->clear();
            }
        } drain_guard{b, &max_age_evicted, &closed_evicted};

        HttpClientConnectionBase* live_to_return = nullptr;
        {
            std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
            if (b->shutdown_) {
                xsink->raiseException("HTTPCLIENT-SHUTDOWN",
                    "connection manager is shutting down");
                return nullptr;  // drain_guard fires
            }
            // Pass the out-vector so max-age-expired conns are collected
            // for close-after-lock-drop instead of being kept in the pool.
            qore_http_manager_ops(b).evictDeadLocked(key, &max_age_evicted, &closed_evicted);
            scan.reset();
            // the connections that have reached max_age were evicted just now: one that was kept, as it was busy,
            // can be reused, as it counts against max_connections_per_host
            live_to_return = qore_http_manager_ops(b).findReusableLocked(key, streaming_send, scan, false);
            // the caller's reference, taken under the pool lock as above
            if (live_to_return) {
                live_to_return->ref();
            }

            // Capacity check
            if (!live_to_return && b->opts_.max_connections_per_host) {
                int count = pool_count_locked();
                if (count >= b->opts_.max_connections_per_host) {
                    // when the sandbox of the calling code allows none of the connections, its denial is the reason
                    // that the caller gets none; otherwise the connections it may use are busy
                    if (!scan.allowed && scan.refused) {
                        scan.raise(xsink);
                    } else if (!scan.allowed && scan.skipped) {
                        // the target is given as connection errors give it: a host that can hold credentials is
                        // masked (qore#8827)
                        qore_raise_access_refusal(xsink, QoreAccessKind::Network,
                            "the network sandbox of the calling code "
                            "cannot use the %d connections to %s:%d, which were opened for code under another "
                            "sandbox and are still being made or lead to destinations it cannot decide on, and no "
                            "further connection can be opened (the limit is %d)", count,
                            qore_msg_host_text(host).c_str(), port, b->opts_.max_connections_per_host);
                    } else {
                        xsink->raiseException("HTTPCLIENT-CAPACITY-ERROR",
                            "all %d connections to %s:%d have reached the "
                            "concurrent stream limit", count, qore_msg_host_text(host).c_str(), port);
                    }
                    return nullptr;  // drain_guard fires
                }
            }
        }
        if (live_to_return) {
            // the evicted connections and the creation of the key are released before a wait for the connection
            drain_guard.drain();
            cg.release();
            return pool_hit(live_to_return, true);
        }

        // 4. Create the connection OUTSIDE the pool lock.  Constructor
        // does DNS resolution + controller submission, both of which
        // can block.
        if (did_connect) {
            *did_connect = true;
        }
        ReferenceHolder<HttpClientConnectionBase> conn(
            b->createConnection(key, host, port, ssl_required, xsink,
                wait_for_ready), xsink);
        if (*xsink || !conn) {
            return nullptr;
        }
#ifdef DEBUG
        if (void (*hook)(HttpClientConnectionBase*) = qore_http_manager_new_connection_hook.load()) {
            hook(*conn);
        }
#endif

        // 5. Reserve a stream slot for the creator and add the
        // connection to the pool under write lock.  Re-check shutdown_
        // in case closeAll raced with us.
        //
        // A connection that is not ready when it is created
        // (acquireConnectionAsyncRef()) can have closed already: its
        // non-blocking connect runs on the I/O thread and can fail
        // before this point, as a connect to a UNIX socket that does
        // not exist or to a port with no listener does.  The
        // reservation is refused on the closed connection; it is not
        // added to the pool, and the caller gets the connection's
        // error.  Its back-pointer is cleared before the creator's
        // reference is released: the I/O thread marks the connection
        // closed, which wakes a thread waiting for it, before it sends
        // the close notification, so the notification can still be to
        // come, and the connection outlives this reference while the I/O
        // thread holds it.
        //
        // The capacity check of step 3 does not count a connection that is
        // still being created, so a creator that took over the creation of
        // another (step 2) can complete when the other's connection has
        // filled the pool: a connection that finds the pool at
        // max_connections_per_host is surplus.  It is not pooled: it is
        // handed to its caller, which holds its stream reservation, with no
        // pool key and no manager back-pointer, so it is not counted against
        // the pool, sends no close notification, and is closed when the
        // caller releases its last reference (qore#8364).
        HttpClientConnectionBase* conn_raw = conn.release();
        bool reserved;
        bool closed = false;
        // true if the pool has reached max_connections_per_host: the connection is not pooled
        bool surplus = false;
        {
            std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
            if (b->shutdown_) {
                wl.unlock();
                ExceptionSink shutdown_xs;
                conn_raw->setManager(nullptr);
                conn_raw->closeConnection(&shutdown_xs);
                conn_raw->deref(&shutdown_xs);
                shutdown_xs.clear();
                xsink->raiseException("HTTPCLIENT-SHUTDOWN",
                    "connection manager is shutting down");
                return nullptr;
            }
            reserved = conn_raw->tryReserveStream(streaming_send);
            // a connection whose close notification has been sent, which can happen after the reservation, gets
            // no pool key: no notification would remove it from the pool (see setPoolKey())
            if (!reserved && (conn_raw->isClosed() || conn_raw->isDraining())) {
                closed = true;
            } else {
                if (b->opts_.max_connections_per_host) {
                    // the connections that have closed or reached max_age since step 3 are evicted first, so that
                    // only live connections count against the limit; they are released after the pool lock by the
                    // drain guard, as in step 3
                    qore_http_manager_ops(b).evictDeadLocked(key, &max_age_evicted, &closed_evicted);
                    surplus = pool_count_locked() >= b->opts_.max_connections_per_host;
                }
                if (!surplus && !conn_raw->setPoolKey(key)) {
                    closed = true;
                }
            }
            if (surplus) {
                // the protocol is observed as for a pooled connection: the caller uses the connection
                b->observed_protocols_.fetch_or(1u << static_cast<unsigned>(conn_raw->getProtocol()),
                    std::memory_order_release);
            } else if (!closed) {
                b->pool_[key].push_back(conn_raw);
                // the pool takes the creator's reference; the caller's is taken under the pool lock as above
                conn_raw->ref();
                // Record the observed protocol in the sticky bitmask — see
                // hasEverObservedProtocol() docs for the race this guards
                // against (H2 eviction between response arrival and the
                // test's isHttp2Active() check).
                b->observed_protocols_.fetch_or(
                    1u << static_cast<unsigned>(conn_raw->getProtocol()),
                    std::memory_order_release);
            }
        }

        if (closed) {
            // the reference of the creator, which the pool would have taken
            struct DetachingReleaser {
                HttpClientConnectionManagerBase* mgr;
                HttpClientConnectionBase* conn;
                ExceptionSink* xsink;
                ~DetachingReleaser() {
                    qore_http_manager_ops(mgr).detachAndDeref(conn, xsink);
                }
            } closed_releaser{b, conn_raw, xsink};
            raise_new_connection_error(conn_raw, xsink);
            return nullptr;
        }

        if (surplus) {
            // the connection does not notify the manager, whose pool does not hold it; the creator's reference
            // becomes the caller's, and the connection is closed when the caller releases it
            conn_raw->setManager(nullptr);
            if (!reserved) {
                ExceptionSink rel_xsink;
                conn_raw->deref(&rel_xsink);
                rel_xsink.clear();
                xsink->raiseException("HTTPCLIENT-CAPACITY-ERROR",
                    "freshly-created connection unexpectedly at capacity");
                return nullptr;
            }
            return conn_raw;
        }

        // The newly-created connection has 0 active streams and 0
        // pending — tryReserveStream cannot fail unless max_streams=0
        // and we just hit some weird ordering edge.  Validate
        // defensively.
        if (!reserved) {
            // the caller's reference; the pool keeps its own
            ExceptionSink rel_xsink;
            conn_raw->deref(&rel_xsink);
            rel_xsink.clear();
            xsink->raiseException("HTTPCLIENT-CAPACITY-ERROR",
                "freshly-created connection unexpectedly at capacity");
            return nullptr;
        }

        return conn_raw;
    }
}

// ============================================================
// createConnection (H1 only in P3)
// ============================================================

bool qore_http_manager_ops::isIdempotentMethod(const char* method) {
    for (const char* m : {"GET", "HEAD", "PUT", "DELETE", "OPTIONS", "TRACE"}) {
        if (!qore_ascii_strcasecmp(method, m)) {
            return true;
        }
    }
    return false;
}

bool qore_http_manager_ops::isCancelPending() {
    return qore_check_cancel(nullptr, "HTTP request");
}

bool qore_http_manager_ops::isConnectionClosedError(ExceptionSink& xsink) {
    // the error code can be an inline short string, which has no node (issue #7038)
    QoreStringDataHelper e(xsink.getExceptionErr());
    return e == "HTTP1-CONNECTION-CLOSED" || e == "HTTP2-CONNECTION-CLOSED" || e == "SOCKET-CLOSED";
}

bool qore_http_manager_ops::isOperationClosed(const HttpClientConnectionBase& conn) {
    if (const Http1ClientConnection* h1 = dynamic_cast<const Http1ClientConnection*>(&conn)) {
        return h1->isOperationClosed();
    }
    if (const Http2ClientConnection* h2 = dynamic_cast<const Http2ClientConnection*>(&conn)) {
        return h2->isOperationClosed();
    }
    const Http3ClientConnection* h3 = dynamic_cast<const Http3ClientConnection*>(&conn);
    return h3 && h3->isOperationClosed();
}

bool qore_http_manager_ops::replaceErrorWithPendingCancel(ExceptionSink& xsink) {
    if (!xsink) {
        return false;
    }
    ExceptionSink cancel_xsink;
    if (!qore_socket_raise_pending_cancel("HTTP request", &cancel_xsink)) {
        return false;
    }
    xsink.clear();
    xsink.assimilate(cancel_xsink);
    return true;
}

//! Returns the TLS configuration for a new connection from the manager's options
static Http1SslConfig get_ssl_config(const HttpClientConnectionManagerBase::Options& opts) {
    Http1SslConfig ssl_cfg;
    ssl_cfg.verify_mode = opts.ssl_verify_mode;
    ssl_cfg.accept_all = opts.accept_all_certs;
    ssl_cfg.cert = opts.client_cert;
    ssl_cfg.key = opts.client_key;
    ssl_cfg.ca_file = opts.ssl_ca_file;
    ssl_cfg.ca_path = opts.ssl_ca_path;
    ssl_cfg.trust_store = opts.ssl_trust_store;
    ssl_cfg.pinned_cert_der = opts.ssl_pinned_cert_der;
    return ssl_cfg;
}

HttpClientConnectionBase* HttpClientConnectionManagerBase::createConnection(
        const std::string& /*key*/, const char* host, int port,
        bool ssl_required, ExceptionSink* xsink, bool wait_for_ready) {
    // Phase P3: H1 only.  Phase P4 added H2 dispatch.  Phase P5 will
    // add H3 (Http3ClientConnection) here.
    // Pass `this` as the manager so the back-pointer is set BEFORE the
    // constructor submits to the I/O controller.  This eliminates the race
    // window where the I/O thread fires onClosedHook before setManager.
    //
    // Adopt the freshly-constructed connection into a ReferenceHolder
    // immediately so its lifetime is anchored to this stack frame.  The
    // H1/H2/H3 constructors submit the socket to the AsyncIoController as
    // part of construction, which means the I/O thread can already be
    // running close-hook teardown and dropping its ref before this
    // function reaches its error-path cleanup.  Holding a strong ref via
    // the holder makes the post-switch / wait_for_ready failure paths
    // (and the success path) ownership-safe regardless of what the I/O
    // thread does in parallel.  Previously `conn` was a raw pointer and
    // a parallel close-hook deref → delete could race the explicit
    // `conn->deref(&dx)` cleanup, producing a glibc double-free abort
    // (observed during burst Discord OAuth2 connection setup in the
    // autostart phase: 7 consecutive autostart-time crashes on
    // 2026-05-12, all in this code path with negative refcount and
    // INVALIDATED_BIT set in the priv).
    ReferenceHolder<HttpClientConnectionBase> conn(xsink);

    // The manager's protocol comes from the client's configuration, but each request names its own target, and
    // the target's transport decides which protocols can serve it: ALPN runs only over TLS and HTTP/3 only over
    // QUIC.  A redirect or a request-local target URL can name a plaintext origin on a manager created for a TLS
    // one, so the protocol is resolved here, where the target's transport is known.  The pool is keyed by host,
    // port, and SSL, so connections resolved differently never share a key.
    HttpClientProtocol protocol = opts_.protocol;
    if (!ssl_required) {
        switch (protocol) {
            case HttpClientProtocol::NEGOTIATE:
                // NEGOTIATE means "HTTP/2 if the server offers it", and the offer is made with ALPN, which
                // requires TLS; a plaintext target uses HTTP/1, as it does for a client configured for plaintext
                protocol = HttpClientProtocol::H1;
                break;
            case HttpClientProtocol::H3:
                if (opts_.protocol_required) {
                    xsink->raiseException("HTTPCLIENT-HTTP3-SSL-REQUIRED", "HTTP/3 was required for this client, "
                        "but it runs over QUIC, which requires TLS, and the request target 'http://%s:%d' is not "
                        "a TLS target", qore_msg_host_text(host).c_str(), port);
                    return nullptr;
                }
                // an opportunistic HTTP/3 upgrade applies to the origin that advertised it, not to a plaintext one
                protocol = HttpClientProtocol::H1;
                break;
            case HttpClientProtocol::H2:
                // an HTTP proxy forwards plaintext requests as HTTP/1.1 requests with absolute URLs; cleartext
                // HTTP/2 cannot be sent through it, and a connection made directly to the target would bypass the
                // proxy
                if (proxy_info_) {
                    if (opts_.protocol_required) {
                        xsink->raiseException("HTTPCLIENT-PROXY-ERROR", "HTTP/2 was required for this client, but "
                            "the request target 'http://%s:%d' is not a TLS target, and cleartext HTTP/2 cannot be "
                            "sent through an HTTP proxy", qore_msg_host_text(host).c_str(), port);
                        return nullptr;
                    }
                    protocol = HttpClientProtocol::H1;
                }
                break;
            default:
                break;
        }
    }

    switch (protocol) {
        case HttpClientProtocol::H1: {
            Http1SslConfig ssl_cfg = get_ssl_config(opts_);
            if (proxy_info_) {
                conn = new Http1ClientConnection(host, port, ssl_required,
                    proxy_info_->host.c_str(), proxy_info_->port,
                    xsink, this, ssl_cfg, proxy_info_->ssl);
            } else {
                conn = new Http1ClientConnection(host, port, ssl_required,
                    xsink, this, ssl_cfg);
            }
            break;
        }
        case HttpClientProtocol::H2: {
            if (proxy_info_ && ssl_required) {
                // H2 through an HTTP proxy: use the NEGOTIATE path which
                // creates an H1 CONNECT tunnel, does SSL+ALPN inside, and
                // adopts the result into an H2 connection.  Fall through
                // to the NEGOTIATE case.
                goto negotiate_case;
            }
            // the server certificate is verified as with any other protocol
            Http1SslConfig ssl_cfg = get_ssl_config(opts_);
            conn = new Http2ClientConnection(host, port, ssl_required,
                opts_.max_streams_per_connection, ssl_cfg, xsink, this);
            break;
        }
        case HttpClientProtocol::H3:
            if (proxy_info_) {
                xsink->raiseException("HTTPCLIENT-PROXY-ERROR",
                    "HTTP/3 (QUIC) connections cannot use HTTP proxies");
                return nullptr;
            }
            conn = new Http3ClientConnection(host, port,
                opts_.max_streams_per_connection, xsink, this,
                opts_.ssl_verify_mode, opts_.accept_all_certs,
                opts_.client_cert, opts_.client_key, opts_.ssl_ca_file, opts_.ssl_ca_path, opts_.ssl_trust_store,
                opts_.ssl_pinned_cert_der);
            break;
        case HttpClientProtocol::NEGOTIATE:
        negotiate_case: {
            // Per-connect ALPN negotiation.  Two paths:
            //
            // 1. Direct (no proxy): runs NegotiatingHttpClientConnection
            //    which does TCP connect + TLS handshake with ALPN offer
            //    {"h2","http/1.1"}, then adopts into H1 or H2.
            //
            // 2. Proxy: creates an H1 connection with proxy_tunnel=true
            //    and ALPN configured.  The H1 poll op handles CONNECT +
            //    SSL upgrade inside the tunnel.  After READY, reads ALPN;
            //    if h2, extracts the socket and adopts into H2.
            //
            // NEGOTIATE requires SSL; a plaintext target is resolved to H1 above, so this case is only
            // reached for a TLS target or through the proxy path of H2, which is itself guarded by
            // ssl_required.  The check is kept so the requirement holds for any future caller.
            if (!ssl_required) {
                xsink->raiseException("HTTPCLIENT-NEGOTIATE-SSL-REQUIRED",
                    "HttpClientProtocol::NEGOTIATE requires SSL (ALPN "
                    "only runs over TLS)");
                return nullptr;
            }

            Http1SslConfig ssl_cfg = get_ssl_config(opts_);

            if (proxy_info_) {
                // the connect phase of the tunneled connection starts now; an HTTP/2 connection adopting its
                // socket completes it and keeps its deadline
                int64_t connect_timeout_us = (int64_t)opts_.connect_timeout_ms * 1000;
                int64_t connect_deadline_us = connect_timeout_us > 0
                    ? q_get_monotonic_us() + connect_timeout_us
                    : 0;
                // Enable ALPN on the H1 socket so the SSL handshake
                // inside the CONNECT tunnel advertises h2+http/1.1.
                ssl_cfg.negotiate_alpn = true;

                // Proxy path: H1 CONNECT tunnel + SSL + ALPN check.
                // The H1 connection's socket is configured with ALPN
                // {"h2","http/1.1"} via the SSL config — setAlpnProtocols
                // is called in buildAndSubmit before the connect op starts.
                //
                // After the CONNECT tunnel + SSL upgrade completes (H1
                // connection reaches READY), we read the negotiated ALPN
                // captured from the async SSL upgrade operation:
                // - "h2" → extract socket, adopt into Http2ClientConnection
                // - "http/1.1" or empty → keep the H1 connection
                ReferenceHolder<Http1ClientConnection> h1(
                    new Http1ClientConnection(host, port, ssl_required,
                        proxy_info_->host.c_str(), proxy_info_->port,
                        xsink, this, ssl_cfg, proxy_info_->ssl),
                    xsink);
                if (*xsink) {
                    // the constructor can have submitted the connection to the I/O thread before it failed
                    if (h1) {
                        h1->setManager(nullptr);
                    }
                    return nullptr;
                }
                h1->setProxyAlpnDeadline(connect_timeout_us, connect_deadline_us);

                // Asynchronous acquisition: hand the CONNECT+TLS+ALPN tunnel straight back in CONNECTING state
                // (with getProtocol() == NEGOTIATE).  The caller waits via registerReadyNotifier() and calls
                // finalizeAsyncConnection() once ready, keeping startPollSendRecv()/startPollSendAndStream()/
                // startPollConnect() non-blocking even behind a silent proxy (qore#9703).
                if (!wait_for_ready) {
                    conn = h1.release();
                    break;
                }

                // the connection enforces connect_timeout itself and reports its own error, so this wait is only a
                // backstop
                bool ready = h1->waitForReadyOrError(getConnectWaitTimeoutMs(), xsink);
                if (!ready || *xsink) {
                    if (!*xsink) {
                        qore_async_io_log(QORE_LOG_LEVEL_WARN,
                            "negotiate-timeout-proxy target='%s:%d' "
                            "timeout_ms=%d",
                            qore_msg_host_text(host).c_str(), port, opts_.connect_timeout_ms);
                        xsink->raiseException("HTTPCLIENT-NEGOTIATE-TIMEOUT",
                            "ALPN negotiation through proxy to %s:%d "
                            "timed out after %d ms",
                            qore_msg_host_text(host).c_str(), port, opts_.connect_timeout_ms);
                    }
                    ExceptionSink dx;
                    h1->setManager(nullptr);
                    h1->closeConnection(&dx);
                    dx.clear();
                    return nullptr;
                }

                std::string alpn_id = h1->getNegotiatedProtocol();

                if (alpn_id == "h2") {
                    // Protocol escalation: extract socket, adopt into H2.
                    QoreObject* adopted_obj = nullptr;
                    QoreSocketObject* adopted_priv = nullptr;
                    h1->setManager(nullptr);
                    if (h1->takeSocketForAlpnEscalation(adopted_obj, adopted_priv, xsink)) {
                        return nullptr;
                    }
                    conn = new Http2ClientConnection(adopted_obj,
                        adopted_priv, host, port,
                        opts_.max_streams_per_connection, xsink, this, connect_timeout_us, connect_deadline_us);
                    if (conn) {
                        qore_http_client_connection_base_ops(conn).inheritOpener(**h1);
                    }
                    // Fall through: any xsink raised here is handled by
                    // the post-switch error block, and the holder will
                    // deref `conn` safely on early return.
                } else {
                    // H1 (or no ALPN) — keep the H1 connection and report HttpClientProtocol::H1 before returning.
                    h1->clearAlpnPending();
                    conn = h1.release();
                }
                break;
            }

            // Direct path (no proxy): use NegotiatingHttpClientConnection.
            ReferenceHolder<NegotiatingHttpClientConnection> neg(
                new NegotiatingHttpClientConnection(host, port, ssl_cfg, opts_.connect_timeout_ms, xsink),
                xsink);
            if (*xsink) {
                return nullptr;
            }

            // Asynchronous acquisition: hand the transitional negotiating
            // connection straight back, in CONNECTING state.  The caller waits
            // on it exactly like any other CONNECTING connection (via
            // registerReadyNotifier) and calls finalizeAsyncConnection() once it
            // reports ready, which morphs it into the concrete H1/H2 connection.
            //
            // Blocking here instead — as this path used to — makes
            // acquireConnectionAsyncRef() synchronous for the whole connect_timeout:
            // the caller's thread sits in waitForReadyOrError() before any poll
            // operation exists, so there is nothing registered with the I/O
            // controller for cancelByOwner() to cancel.  A PollingConnectionMonitor
            // ping to an unresponsive TLS peer was therefore uncancelable, and
            // stopClear() blocked for the entire connect_timeout.
            if (!wait_for_ready) {
                conn = neg.release();
                break;
            }

            // Synchronous acquisition: block until ALPN is decided, then morph
            // here so the caller gets a ready concrete connection as before.
            // The connection enforces connect_timeout itself and reports its
            // own error, so this wait is only a backstop.
            bool ready = neg->waitForReadyOrError(getConnectWaitTimeoutMs(), xsink);
            if (!ready || *xsink) {
                if (!*xsink) {
                    // Diagnostic: surface the inner negotiate poll op's
                    // current state and elapsed-since-submit so the
                    // qorus-core log shows which step the state machine
                    // was stuck in when the timeout fired.  See
                    // /tmp/httpclient-negotiate-timeout-investigation.md
                    // for the audit that motivated this instrumentation.
                    // the submit time is on the monotonic clock (#6150)
                    int64_t now_us = q_get_monotonic_us();
                    int64_t submit_us = neg->getNegSubmitTimeUs();
                    int64_t elapsed_us = submit_us > 0 ? (now_us - submit_us) : -1;
                    const char* neg_state = neg->getNegStateName();
                    qore_async_io_log(QORE_LOG_LEVEL_WARN,
                        "negotiate-timeout target='%s:%d' state='%s' "
                        "elapsed_us=%lld timeout_ms=%d",
                        qore_msg_host_text(host).c_str(), port, neg_state, (long long)elapsed_us,
                        opts_.connect_timeout_ms);
                    xsink->raiseException("HTTPCLIENT-NEGOTIATE-TIMEOUT",
                        "ALPN negotiation with %s:%d timed out after %d ms "
                        "(neg state: %s)",
                        qore_msg_host_text(host).c_str(), port, opts_.connect_timeout_ms, neg_state);
                }
                ExceptionSink dx;
                neg->closeConnection(&dx);
                dx.clear();
                return nullptr;
            }

            // Hand off the adopted socket to the concrete H1 or H2
            // connection.  The adopt-socket ctor submits the socket
            // back to the AsyncIoController under its own poll op.
            // The post-switch xsink check + the holder handle the error
            // path; no explicit deref needed here.
            conn = neg->takeOver(opts_.max_streams_per_connection, this, xsink);
            // The neg helper is taken over; its destructor (on
            // ReferenceHolder scope exit) will not double-close the
            // socket.
            break;
        }
    }
    if (*xsink || !conn) {
        if (conn) {
            // Synchronize with the I/O thread before the holder derefs.
            // If the constructor partially succeeded (submitted to the
            // AsyncIoController) and then failed, the I/O thread can be
            // mid-setClosed/setError on this conn's priv.  Without this
            // explicit close-and-cancel, the destructor chain (via the
            // holder dtor) racing with the I/O thread's deref produces a
            // glibc tcache double-free at delete this (observed crash
            // signature: conn priv at function-exit with INVALIDATED_BIT
            // set, on_closed_hook_fired=true, manager_ still set,
            // pool_key_="" — i.e. the partial-construction error path
            // bypassed the wait_for_ready cleanup).  setManager(nullptr)
            // disables the close-hook callback into the manager so the
            // synchronous closeConnection below cannot re-enter the
            // manager from the I/O thread.
            conn->setManager(nullptr);
            ExceptionSink dx;
            conn->closeConnection(&dx);
            dx.clear();
        }
        // The holder derefs `conn` (if any) safely on scope exit.
        return nullptr;
    }

    // If the caller wants a synchronous, already-READY connection (the
    // historical behavior), wait here.  Otherwise return immediately —
    // the connection is already submitted to the I/O controller and the
    // caller will wait asynchronously (typically via
    // AbstractHttpPollConnectionPriv::registerReadyNotifier).
    if (wait_for_ready) {
#ifdef DEBUG
        // tests are told here that a synchronous acquisition waits for its new connection (qore#8301)
        if (!conn->wasReady()) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::ConnectWait);
        }
#endif
        // the connection enforces connect_timeout itself and reports its own error, so this wait is only a backstop;
        // it ends at once if the thread is cancelled or its program interrupted (qore#8301)
        bool ready = conn->waitForReadyOrError(getConnectWaitTimeoutMs(), xsink);
        if (!ready || *xsink) {
            if (!*xsink) {
                xsink->raiseException("HTTPCLIENT-CONNECT-ERROR",
                    "connection to %s:%d timed out after %d ms",
                    qore_msg_host_text(host).c_str(), port, opts_.connect_timeout_ms);
            }
            conn->setManager(nullptr);
            ExceptionSink dx;
            conn->closeConnection(&dx);
            dx.clear();
            // Holder derefs `conn` on scope exit.
            return nullptr;
        }
    }

    // Push the per-connection options; a negotiating connection gets them again as a concrete connection in
    // finalizeAsyncConnection()
    qore_http_manager_ops(this).applyConnectionOptions(*conn);

    // Transfer ownership of the strong ref to the caller.
    return conn.release();
}

// ============================================================
// releaseConnection / closeAndEvict / closeAll
// ============================================================

HttpClientConnectionBase* HttpClientConnectionManagerBase::finalizeAsyncConnection(
        HttpClientConnectionBase* conn, bool reserve_stream, ExceptionSink* xsink) {
    if (!conn) {
        return nullptr;
    }

    // Nothing to morph: every fixed-protocol connection, and any connection that
    // a previous caller has already finalized.  Hand back a reference so callers
    // can treat the result uniformly.
    NegotiatingHttpClientConnection* neg = dynamic_cast<NegotiatingHttpClientConnection*>(conn);
    if (!neg) {
        Http1ClientConnection* h1 = dynamic_cast<Http1ClientConnection*>(conn);
        if (!h1 || !h1->isAlpnPending()) {
            conn->ref();
            return conn;
        }

        // Async proxy-tunnel ALPN finalization (qore#9703): either keep the H1 connection (clearing alpn_pending
        // so getProtocol() reports H1) or escalate its socket into Http2ClientConnection and swap it in the pool.
        std::string alpn_id = h1->getNegotiatedProtocol();
        if (alpn_id == "h2") {
            QoreObject* adopted_obj = nullptr;
            QoreSocketObject* adopted_priv = nullptr;
            if (h1->takeSocketForAlpnEscalation(adopted_obj, adopted_priv, xsink)) {
                closeAndEvict(h1, xsink);
                return nullptr;
            }
            ReferenceHolder<HttpClientConnectionBase> concrete(
                new Http2ClientConnection(adopted_obj, adopted_priv,
                    h1->getTargetHost(), h1->getTargetPort(),
                    opts_.max_streams_per_connection, xsink, this,
                    h1->getProxyAlpnTimeoutUs(), h1->getProxyAlpnDeadlineUs()),
                xsink);
            if (*xsink || !concrete) {
                if (!*xsink) {
                    xsink->raiseException("HTTPCLIENT-NEGOTIATE-ERROR",
                        "ALPN negotiation through proxy to %s:%d could not be handed over to HTTP/2",
                        h1->getTargetHost(), h1->getTargetPort());
                }
                if (concrete) {
                    concrete->setManager(nullptr);
                }
                closeAndEvict(h1, xsink);
                return nullptr;
            }
            qore_http_client_connection_base_ops(*concrete).inheritOpener(*h1);
            qore_http_manager_ops(this).applyConnectionOptions(*concrete);
            return qore_http_manager_ops(this).swapNegotiatedConnection(h1, concrete.release(),
                reserve_stream, xsink);
        }

        if (h1->finalizeAlpnAsH1(xsink)) {
            closeAndEvict(h1, xsink);
            return nullptr;
        }
        observed_protocols_.fetch_or(1u << static_cast<unsigned>(HttpClientProtocol::H1),
            std::memory_order_release);
        h1->ref();
        return h1;
    }

    // takeOver() requires ALPN to have been decided; the caller establishes this
    // by waiting for the connection to report ready.
    ReferenceHolder<HttpClientConnectionBase> concrete(
        neg->takeOver(opts_.max_streams_per_connection, this, xsink), xsink);
    if (*xsink || !concrete) {
        if (!*xsink) {
            xsink->raiseException("HTTPCLIENT-NEGOTIATE-ERROR",
                "ALPN negotiation with %s:%d could not be handed over to a concrete "
                "connection", qore_msg_host_text(neg->getTargetHost()).c_str(), neg->getTargetPort());
        }
        // a concrete connection that failed is released by the holder; the I/O thread can still hold it
        if (concrete) {
            concrete->setManager(nullptr);
        }
        // The transitional connection is defunct either way; evict it so no
        // half-negotiated entry is left behind for the next acquire.
        closeAndEvict(neg, xsink);
        return nullptr;
    }

    // the negotiating connection did not keep the per-connection options
    qore_http_manager_ops(this).applyConnectionOptions(*concrete);

    return qore_http_manager_ops(this).swapNegotiatedConnection(neg, concrete.release(), reserve_stream, xsink);
}

HttpClientConnectionBase* qore_http_manager_ops::swapNegotiatedConnectionImpl(HttpClientConnectionManagerBase* b, HttpClientConnectionBase* neg,
        HttpClientConnectionBase* concrete_conn, bool reserve_stream, ExceptionSink* xsink) {
    ReferenceHolder<HttpClientConnectionBase> concrete(concrete_conn, xsink);
#ifdef DEBUG
    // tests hold the swap to let a close of the client's connections complete after the hand-over
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::Swap);
#endif
    HttpClientConnectionBase* concrete_raw = *concrete;
    const std::string key = neg->getPoolKey();

    // Swap the transitional entry for the concrete one under the write lock, so
    // a concurrent acquire never sees both or neither.
    bool swapped = false;
    // true if the transitional connection was removed from the pool here, as the concrete one has closed already
    bool neg_evicted = false;
    // true if the concrete connection was swapped into the pool of a retired manager (qore#7741)
    bool retired_swap = false;
    // true if the caller's stream of the concrete connection is reserved, as requested with reserve_stream: the
    // reservation is refused by a connection that is closed, draining or closing for its idle timeout, which a new
    // connection can be already (its close notification has run, or the server sent GOAWAY right after SETTINGS)
    bool reserved = false;
    {
        std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
        auto it = b->pool_.find(key);
        if (it != b->pool_.end()) {
            for (auto cit = it->second.begin(); cit != it->second.end(); ++cit) {
                if (*cit == neg) {
                    if (concrete_raw->setPoolKey(key)) {
                        *cit = concrete_raw;
                        concrete.release();  // the pool takes this reference
                        swapped = true;
                    } else {
                        // the concrete connection's close notification has been sent: it cannot be pooled, as no
                        // notification would remove it, and the transitional entry is defunct
                        it->second.erase(cit);
                        if (it->second.empty()) {
                            b->pool_.erase(it);
                        }
                        neg_evicted = true;
                    }
                    break;
                }
            }
        }
        if (swapped) {
            // the caller's reference is taken while the pool holds the connection: a close of the connection, which a
            // retired manager's connection makes itself when idle, can release the pool's reference as soon as the
            // lock is released (as in acquire, qore#6303)
            concrete_raw->ref();
            // the connection of a request in progress on a retired manager closes itself when the request has ended
            // (qore#7741); the hook is set below, outside the lock
            retired_swap = b->shutdown_;
        }
        if (swapped) {
            b->observed_protocols_.fetch_or(
                1u << static_cast<unsigned>(concrete_raw->getProtocol()),
                std::memory_order_release);
            if (reserve_stream) {
                // a freshly-adopted connection has no streams yet, but it can already accept no request
                reserved = concrete_raw->tryReserveStream(false);
            }
        }
    }
    if (!swapped && reserve_stream) {
        // the concrete connection is not pooled; it can be closed already (neg_evicted)
        reserved = concrete_raw->tryReserveStream(false);
    }
    // the hand-over fails if the requested reservation was refused: the caller keeps its reservation of the
    // transitional connection, which it releases as for any failed hand-over (qore#7309)
    bool failed = reserve_stream && !reserved;
    // the error of a concrete connection that refused the reservation as it has closed (ex: a TLS error or a reset by
    // the peer right after the negotiation); taken while the caller's reference keeps the connection alive
    ReferenceHolder<QoreHashNode> failed_err(xsink);
    if (failed) {
        failed_err = concrete_raw->getReferencedErrorInfo();
    }

    if (retired_swap) {
        concrete_raw->setIdleTimeoutHook(1);
    }

    // Release the stream slot the acquire reserved on the transitional
    // connection.  Its remaining references are the caller's (which the caller
    // drops itself) and, when it was still pooled, the pool's, dropped below.
    // The caller's reservation is handed over here: it owns the one reserved on
    // the concrete connection above (with reserve_stream), or none, and does not
    // release the transitional connection's (qore#7309).  A failed hand-over
    // leaves it to the caller.
    if (!failed) {
        neg->releaseStreamReservation();
    }

    // The transitional connection left the pool here (swapped or neg_evicted): a close notification that it sends
    // later must not reach the manager, as it would queue its pointer for a connection that is no longer pooled, and
    // a connection made later at the same address and pooled under the same key would be removed by it
    if (swapped || neg_evicted) {
        neg->setManager(nullptr);
    }

    if (swapped) {
        // The pool owns the reference given up by concrete.release() above; the
        // caller gets its own.  Drop the pool's reference to the transitional
        // connection it no longer holds.
        // (the caller's reference was taken above, under the pool lock)
        neg->deref(xsink);
        if (failed) {
            // the caller's reference to the concrete connection, which stays pooled until its close notification
            // removes it
            concrete_raw->deref(xsink);
        }
    } else {
        // Either the transitional connection was evicted while ALPN was in flight (a racing closeAll(), max-age
        // eviction or closeAndEvict(), each of which already dropped the pool's reference), or it was removed above
        // because the concrete connection's close notification has been sent (neg_evicted), in which case the
        // pool's reference is dropped here.  The concrete connection never enters the pool, so it is closed when the
        // caller derefs it; one whose notification has been sent is closed already: it refuses a requested
        // reservation, and the hand-over fails below with the connection's error.  Otherwise the holder's reference
        // becomes the caller's.
        // the caller's connection can outlive this manager, so it must not send its close notification here
        concrete_raw->setManager(nullptr);
        if (!failed) {
            concrete.release();
        }
        if (neg_evicted) {
            // the reference of the pool to the transitional connection, removed above
            neg->deref(xsink);
        }
    }
    if (failed) {
        // the holder releases a concrete connection that was not pooled; a connection that closed with an error
        // reports it, as a request on it would have
        // note: the values can be held in inline short string storage, which has no QoreStringNode; the helpers
        // must stay in scope while the char pointers are used
        QoreStringDataHelper ev(failed_err ? failed_err->getKeyValue("err") : QoreValue());
        QoreStringDataHelper dv(failed_err ? failed_err->getKeyValue("desc") : QoreValue());
        if (ev) {
            xsink->raiseException(ev.c_str(), "%s", dv ? dv.c_str() : "the connection closed");
        } else {
            xsink->raiseException("HTTPCLIENT-STATE-ERROR", "cannot submit a request on the connection to %s:%d: "
                "the connection that its ALPN negotiation handed over to accepts no request (it is closed or "
                "draining)", qore_msg_host_text(neg->getTargetHost()).c_str(), neg->getTargetPort());
        }
        return nullptr;
    }
    return concrete_raw;
}

void qore_http_manager_ops::applyConnectionOptionsImpl(HttpClientConnectionManagerBase* b, HttpClientConnectionBase* conn) {
    // Push the configured idle timeout into the protocol's poll-op
    // proactive-close machinery.  Mirrors the Qore-side wiring at
    // qlib/HttpClientIo/HttpClientConnectionManager.qc:1684-1689.
    // H1/H2 override setIdleTimeoutHook to call their setIdleTimeout;
    // H3 uses ngtcp2's own idle/keepalive timers and inherits the
    // base no-op.  Safe to call before or after wait_for_ready — the
    // hook is idempotent and a no-op while the poll op is unbuilt.
    bool shut_down;
    {
        std::shared_lock<std::shared_mutex> rl(b->pool_lock_);
        shut_down = b->shutdown_;
    }
    if (shut_down) {
        // a connection of a retired manager closes itself when its request has ended (qore#7741)
        conn->setIdleTimeoutHook(1);
    } else if (b->opts_.idle_timeout_ms > 0) {
        conn->setIdleTimeoutHook((int64_t)b->opts_.idle_timeout_ms * 1000LL);
    }
    if (b->opts_.max_response_body_size > 0) {
        conn->setMaxResponseBodySizeHook(b->opts_.max_response_body_size);
    }
    if (b->opts_.assumed_encoding) {
        conn->setAssumedEncodingHook(b->opts_.assumed_encoding);
    }
}

void HttpClientConnectionManagerBase::releaseConnection(HttpClientConnectionBase* conn) {
    if (!conn) {
        return;
    }
    // Decrement the pending stream reservation.  The active stream count
    // (tracked inside the poll op) is decremented separately when the
    // request completes.
    conn->releaseStreamReservation();
}

void HttpClientConnectionManagerBase::closeAndEvict(HttpClientConnectionBase* conn,
        ExceptionSink* xsink) {
    if (!conn) {
        return;
    }

    // The caller can have a cancellation pending, as when the source of a streamed body was cancelled: it is deferred
    // until the connection is closed and released, as in abandonRequest(), and raised at the caller's next
    // cancellation point (qore#9734)
    QoreCancelDeferralHelper cdh;

    // Find and remove from pool using the stashed pool key for O(1) lookup.
    {
        std::unique_lock<std::shared_mutex> wl(pool_lock_);
        const std::string& key = conn->getPoolKey();
        if (key.empty()) {
            return;
        }
        auto it = pool_.find(key);
        if (it == pool_.end()) {
            return;
        }
        auto& conns = it->second;
        for (auto cit = conns.begin(); cit != conns.end(); ++cit) {
            if (*cit == conn) {
                conns.erase(cit);
                if (conns.empty()) {
                    pool_.erase(it);
                }
                goto found;
            }
        }
        // Not found in this key's vector — already evicted.
        return;
    }
found:
    // Null the manager back-pointer so the impending closeConnection's
    // setClosed → onClosedHook does NOT call back into us (we already
    // removed it from the pool — the callback would be a no-op anyway,
    // but cleanly breaks the back-pointer).  setManager lives on the
    // base class so this works generically for H1/H2/H3.
    conn->setManager(nullptr);
    conn->closeConnection(xsink);
    conn->deref(xsink);
}

void HttpClientConnectionManagerBase::abandonRequest(HttpClientConnectionBase* conn,
        int64_t stream_id) {
    if (!conn || stream_id < 0) {
        return;
    }
    // The caller reaches this path with an exception already pending on its
    // own sink — most often THREAD-CANCELLED, whose flag stays set until the
    // caller clears it.  Every lock and wait below would otherwise be a
    // cancellation point that aborts the cleanup half-way, stranding exactly
    // the request we are here to abandon.  Defer delivery for the duration;
    // the pending request (and its reason) survives untouched and is raised
    // again at the caller's next cancellation point.
    QoreCancelDeferralHelper cdh;

    // A private sink: cleanup diagnostics must not displace the exception
    // that ended the caller's wait.
    ExceptionSink cleanup_xsink;
    if (conn->cancelRequest(stream_id, &cleanup_xsink)) {
        // The request was still in flight.  cancelRequest() has settled its
        // completion action (for H3, the thread that dispatches the responses
        // that arrived before the request was registered settles it, if it
        // is doing so; qore#8214) and stopped the exchange on the wire; for H1 an
        // exchange that already started also closed the connection, since
        // HTTP/1.1 cannot resynchronize mid-response.  Evict such a
        // connection now instead of leaving it for the next checkout to
        // notice, so the pool never hands out a connection whose peer state
        // we cannot account for.  A multiplexed connection that reset only
        // this stream is still healthy and stays in the pool.  If the stream
        // could not be reset, the peer goes on sending a response that nobody
        // reads, without end for an endless one, and the stream keeps one of
        // the places that the peer grants: such a connection is closed, too
        // (qore#9723).
        if (cleanup_xsink || conn->isClosed()) {
            closeAndEvict(conn, &cleanup_xsink);
        }
    }
    cleanup_xsink.clear();
}

void HttpClientConnectionManagerBase::closeAll(ExceptionSink* xsink) {
    // Drain the pool into a local vector under the write lock, then
    // process each connection without the lock held.  setManager(nullptr)
    // is a callback-lifetime handshake and closeConnection can enter the
    // controller, so neither operation may run while pool_lock_ is held.
    std::vector<HttpClientConnectionBase*> drained;
    {
        std::unique_lock<std::shared_mutex> wl(pool_lock_);
        if (shutdown_ && pool_.empty()) {
            return;
        }
        shutdown_ = true;
        for (auto& kv : pool_) {
            for (HttpClientConnectionBase* conn : kv.second) {
                drained.push_back(conn);
            }
        }
        pool_.clear();
    }

    // Wake any thread waiting in acquireConnection's create_cond_ wait.
    {
        std::lock_guard<std::mutex> cl(create_lock_);
        creating_.clear();
        create_cond_.notify_all();
    }

    // For each drained connection: null the manager back-pointer
    // (lifetime contract section 7.3), close, and deref.  setManager
    // lives on the base class so this works generically.
    for (HttpClientConnectionBase* conn : drained) {
        conn->setManager(nullptr);
        ExceptionSink local_xs;
        conn->closeConnection(&local_xs);
        local_xs.clear();
        conn->deref(xsink);
    }

    // setManager(nullptr) above is a callback-lifetime handshake, so no
    // pooled connection can append another notification after this point.
    // Notifications are non-owning and the pool refs have now been drained.
    {
        std::lock_guard<std::mutex> cl(closed_lock_);
        closed_connections_.clear();
    }
}

void qore_http_manager_ops::retireImpl(HttpClientConnectionManagerBase* b) {
    // the idle connections, taken from the pool, and the connections with requests, which stay in it until they close
    std::vector<HttpClientConnectionBase*> idle;
    std::vector<HttpClientConnectionBase*> busy;
    {
        std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
        if (b->shutdown_) {
            return;
        }
        b->shutdown_ = true;
        for (auto it = b->pool_.begin(); it != b->pool_.end();) {
            auto& conns = it->second;
            for (auto cit = conns.begin(); cit != conns.end();) {
                HttpClientConnectionBase* conn = *cit;
                // the reservations are read first: no reservation is taken while the pool is locked for writing, and
                // a submit counts its active stream before it releases its reservation, so a request that is being
                // submitted is in one of the two counts (as in evictDeadLockedImpl())
                if (qore_http_client_connection_base_ops(conn).isIdle()) {
                    idle.push_back(conn);
                    cit = conns.erase(cit);
                } else {
                    // a reference of our own for the hook below, taken while the pool holds the connection
                    conn->ref();
                    busy.push_back(conn);
                    ++cit;
                }
            }
            if (conns.empty()) {
                it = b->pool_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // an acquire waiting for a connection being created sees the shutdown
    {
        std::lock_guard<std::mutex> cl(b->create_lock_);
        b->creating_.clear();
        b->create_cond_.notify_all();
    }

    // the idle connections are closed now, as in closeAll(), which takes the pool's references
    for (HttpClientConnectionBase* conn : idle) {
        conn->setManager(nullptr);
        ExceptionSink xs;
        conn->closeConnection(&xs);
        xs.clear();
        conn->deref(&xs);
        xs.clear();
    }

    // each connection with requests closes itself with its idle timeout when its last request has ended; one that has
    // become idle meanwhile is closed now, as its idle deadline can be armed with the earlier timeout
    for (HttpClientConnectionBase* conn : busy) {
        // a hold of a client that is pinned to the connection ends with the manager, which gives the connection to no
        // further request (qore#9677)
        conn->setIdleCloseHold(false);
        conn->setIdleTimeoutHook(1);
        ExceptionSink xs;
        // the pending count first, as above; a connection with neither can take no new request, as the manager is
        // shut down
        if (qore_http_client_connection_base_ops(conn).isIdle()) {
            b->closeAndEvict(conn, &xs);
            xs.clear();
        }
        conn->deref(&xs);
        xs.clear();
    }
}

bool qore_http_manager_ops::reapRetiredImpl(HttpClientConnectionManagerBase* b) {
    {
        // a manager that is about to be retired can still get a connection, whatever its pool holds (qore#9663); once
        // it is shut down, a connection is only put in the pool in the place of one that is in it
        std::shared_lock<std::shared_mutex> rl(b->pool_lock_);
        if (!b->shutdown_) {
            return false;
        }
    }
    ExceptionSink xs;
    // the close notifications of the I/O thread, then the connections closed without one
    qore_http_manager_ops(b).processClosedConnections(&xs);
    xs.clear();
    std::vector<HttpClientConnectionBase*> to_deref;
    bool empty;
    {
        std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
        for (auto it = b->pool_.begin(); it != b->pool_.end();) {
            auto& conns = it->second;
            for (auto cit = conns.begin(); cit != conns.end();) {
                if ((*cit)->isClosed()) {
                    to_deref.push_back(*cit);
                    cit = conns.erase(cit);
                } else {
                    ++cit;
                }
            }
            if (conns.empty()) {
                it = b->pool_.erase(it);
            } else {
                ++it;
            }
        }
        empty = b->pool_.empty();
    }
    for (HttpClientConnectionBase* conn : to_deref) {
        qore_http_manager_ops(b).detachAndDeref(conn, &xs);
        xs.clear();
    }
    return empty;
}

bool HttpClientConnectionManagerBase::hasProtocolInPool(HttpClientProtocol proto) const {
    std::shared_lock<std::shared_mutex> rl(pool_lock_);
    for (const auto& kv : pool_) {
        for (const auto* conn : kv.second) {
            if (conn->getProtocol() == proto) {
                return true;
            }
        }
    }
    return false;
}

bool HttpClientConnectionManagerBase::hasEverObservedProtocol(
        HttpClientProtocol proto) const {
    const unsigned bit = 1u << static_cast<unsigned>(proto);
    return (observed_protocols_.load(std::memory_order_acquire) & bit) != 0;
}

int HttpClientConnectionManagerBase::getPoolSize() const {
    std::shared_lock<std::shared_mutex> rl(pool_lock_);
    int total = 0;
    for (const auto& kv : pool_) {
        total += (int)kv.second.size();
    }
    return total;
}

int HttpClientConnectionManagerBase::getOpenPoolSize() const {
    std::shared_lock<std::shared_mutex> rl(pool_lock_);
    int total = 0;
    for (const auto& kv : pool_) {
        for (const HttpClientConnectionBase* conn : kv.second) {
            if (conn && !conn->isClosed()) {
                ++total;
            }
        }
    }
    return total;
}

int HttpClientConnectionManagerBase::getConnectionCount(const char* host, int port) const {
    return getConnectionCount(host, port, false) + getConnectionCount(host, port, true);
}

int HttpClientConnectionManagerBase::getConnectionCount(const char* host, int port, bool ssl) const {
    std::string key = qore_http_manager_ops(this).poolKey(host, port, ssl);
    std::shared_lock<std::shared_mutex> rl(pool_lock_);
    auto it = pool_.find(key);
    return (it == pool_.end()) ? 0 : (int)it->second.size();
}

// ============================================================
// processClosedConnections — drain I/O-thread close notifications
// ============================================================

void qore_http_manager_ops::processClosedConnectionsImpl(HttpClientConnectionManagerBase* b, ExceptionSink* xsink) {
    std::vector<HttpClientConnectionManagerBase::ClosedConnectionNotification> closed;
    {
        std::lock_guard<std::mutex> cl(b->closed_lock_);
        closed.swap(b->closed_connections_);
    }
    if (closed.empty()) {
        return;
    }

    std::vector<HttpClientConnectionBase*> to_deref;
    {
        std::unique_lock<std::shared_mutex> wl(b->pool_lock_);
        for (const auto& notification : closed) {
            auto it = b->pool_.find(notification.key);
            if (it == b->pool_.end()) {
                continue;
            }
            auto& conns = it->second;
            for (auto cit = conns.begin(); cit != conns.end(); ++cit) {
                if (*cit == notification.conn) {
                    to_deref.push_back(notification.conn);
                    conns.erase(cit);
                    if (conns.empty()) {
                        b->pool_.erase(it);
                    }
                    break;
                }
            }
        }
    }
    for (auto* conn : to_deref) {
        qore_http_manager_ops(b).detachAndDeref(conn, xsink);
    }
}

// ============================================================
// onConnectionClosed (called from connection's onClosedHook)
// ============================================================

void HttpClientConnectionManagerBase::onConnectionClosed(HttpClientConnectionBase* conn) {
    if (!conn) {
        return;
    }
    // Never take pool_lock_ here.  This callback normally runs while the
    // global async I/O thread is still unwinding a protocol connection.  A
    // concurrent checkout can hold pool_lock_ while entering that connection;
    // waiting for the pool here would create an ABBA deadlock and stall every
    // async server/client using the controller.
    const std::string& key = conn->getPoolKey();
    if (!key.empty()) {
        std::lock_guard<std::mutex> cl(closed_lock_);
        closed_connections_.push_back({conn, key});
    }
    // Wake any thread waiting in create_cond_ for this key — we don't
    // know the key, so notify all.  Acceptable: spurious wakeups just
    // re-check the pool.
    {
        std::lock_guard<std::mutex> cl(create_lock_);
        create_cond_.notify_all();
    }
}

// ============================================================
// request convenience method
// ============================================================

QoreHashNode* HttpClientConnectionManagerBase::request(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        int timeout_ms, ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    return request(method, scheme, host, port, path, headers, body, body_len, timeout_ms, xsink, event_sink,
        nullptr);
}

QoreHashNode* HttpClientConnectionManagerBase::request(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        int timeout_ms, ExceptionSink* xsink, HttpClientEventSink* event_sink, bool* submitted) {
    return qore_http_manager_ops(this).request(method, scheme, host, port, path, headers, body, body_len, timeout_ms,
        xsink, event_sink, submitted, false);
}

QoreHashNode* qore_http_manager_ops::request(const char* method, const char* scheme, const char* host, int port,
        const char* path, const QoreHashNode* headers, const void* body, size_t body_len, int timeout_ms,
        ExceptionSink* xsink, HttpClientEventSink* event_sink, bool* submitted, bool progress) {
    SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionManagerBase", "request", xsink);
    if (*xsink) {
        return nullptr;
    }

    // RFC 9110 section 9.2.2: a request that its connection refused when it was submitted, because the connection
    // was found closed (by the peer, or by a timer that expired between the checkout and the submit), was never
    // sent, so it is repeated once on a new connection whatever its method (qore#7385); an idempotent request is
    // also repeated when the connection fails after it was sent, before a response is received: a connection that
    // has served a request can be closed by the peer while it waits in the pool, which is only detected then (see
    // requestOnceImpl())
    for (int attempt = 0; ; ++attempt) {
        bool retry = false;
        QoreHashNode* rv = requestOnce(method, scheme, host, port, path, headers, body, body_len, timeout_ms, xsink,
            event_sink, !attempt ? &retry : nullptr, nullptr, submitted, progress);
        if (!retry) {
            return rv;
        }
        assert(!rv);
        xsink->clear();
    }
}

bool qore_http_client_request_read_pass(HttpClientConnectionBase* conn,
        const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
    assert(conn);
    if (auto* h1 = dynamic_cast<Http1ClientConnection*>(conn)) {
        return h1->requestReadPass(waiter);
    }
    if (auto* h2 = dynamic_cast<Http2ClientConnection*>(conn)) {
        return h2->requestReadPass(waiter);
    }
    if (auto* h3 = dynamic_cast<Http3ClientConnection*>(conn)) {
        return h3->requestReadPass(waiter);
    }
    return false;
}

namespace {
//! Gives back the stream reservation of a manager's acquire exactly once, with the manager's releaseConnection()
/** A connection returned by HttpClientConnectionManagerBase::acquireConnectionRef() is given back with
    HttpClientConnectionManagerBase::releaseConnection() after the submit of its request returns (on success or
    failure): both are virtual, and a manager that overrides the acquire releases what it reserved in its own
    releaseConnection(), so the manager's request functions release through it, not on the connection (qore#7309).
    The destructor gives back a reservation that is still held, on every path out of the scope.
*/
class ManagerStreamReservation {
public:
    ManagerStreamReservation(HttpClientConnectionManagerBase* mgr, HttpClientConnectionBase* conn) : mgr(mgr),
            conn(conn) {
    }

    ~ManagerStreamReservation() {
        release();
    }

    ManagerStreamReservation(const ManagerStreamReservation&) = delete;
    ManagerStreamReservation& operator=(const ManagerStreamReservation&) = delete;

    //! Gives back the reservation now, if it is held; later calls and the destructor do nothing
    void release() {
        if (conn) {
            HttpClientConnectionBase* c = conn;
            conn = nullptr;
            mgr->releaseConnection(c);
        }
    }

private:
    HttpClientConnectionManagerBase* mgr;
    HttpClientConnectionBase* conn;
};
}

QoreHashNode* qore_http_manager_ops::requestOnceImpl(HttpClientConnectionManagerBase* b, const char* method, const char* scheme, const char* host, int port, const char* path, const QoreHashNode* headers, const void* body, size_t body_len, int timeout_ms, ExceptionSink* xsink, HttpClientEventSink* event_sink, bool* retry, HttpClientConnectionBase* pinned, bool* submitted, bool progress) {
    assert(!pinned || !retry);
    // report to the caller whether the request reached a stream (see the header); not yet (qore#7247)
    if (submitted) {
        *submitted = false;
    }
    HttpClientConnectionBase* conn = pinned
        ? qore_http_manager_ops(b).acquirePinned(pinned, host, port, !strcmp(scheme, "https"), false, xsink)
        : qore_http_manager_ops(b).acquireConnectionRefForSink(scheme, host, port, false, event_sink, xsink);
    if (!conn || *xsink) {
        return nullptr;
    }
    // a request on a connection that has not served one fails for a reason of its own and is not repeated
    if (retry && !conn->hasServedRequest()) {
        retry = nullptr;
    }
    // A strong ref for the duration of request(), returned by the acquire.  The pool holds its
    // own ref; the I/O thread may fire onConnectionClosed → deref at any
    // time (even during our blocking Future wait), so without this extra
    // ref the connection can be freed under us.
    // RAII deref — fires on every return path below.
    ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
    // the stream reservation that the acquire took for this request is given back once, after the submit, whatever
    // its result, with the manager's releaseConnection(), the counterpart of its acquire (qore#7309)
    ManagerStreamReservation reservation(b, conn);
#ifdef DEBUG
    // a test holds the request here, with a stream of the connection reserved and nothing submitted (#6165)
    QoreHttpClientDrainDebug::get().holdAfterReserve();
#endif

    // a cancellation, an interrupt or a sandbox limit (ex: a memory limit) raised while the request waits to
    // be handed to the I/O thread (submitQuicRequestNoWake(), AsyncIoControllerPriv::exec()) can leave
    // submitRequest() reporting failure after the request has already reached the stream.  A memory limit
    // does not stay pending (the use may be back under the limit), so the raise count is captured here and
    // compared below to tell the caller the request was submitted and must not be replayed (qore#7247)
    const unsigned raise_count_before_submit = qore_get_cancel_raise_count();
    ReferenceHolder<QoreHashNode> submit_result(
        conn->submitRequest(method, path, headers, body, body_len, xsink, event_sink), xsink);
    // a submitted request is counted as an active stream of the connection: its reservation is released, as is the
    // reservation of a request that the connection refused, before a repeat of the request acquires another one
    reservation.release();
#ifdef DEBUG
    // a test turns the submit into a failure after the request reached a stream, with a sandbox limit's error
    // and the thread cancel-raise count bumped but nothing pending (and, for mode 2, the connection also found
    // closed), to reproduce a non-pending limit raised during the hand-off to the I/O thread (qore#7247)
    const int dbg_raise_after_submit = (submit_result && !*xsink)
        ? QoreHttpClientDrainDebug::get().takeRaiseAfterSubmit()
        : 0;
    if (dbg_raise_after_submit) {
        b->abandonRequest(conn, submit_result->getKeyValue("stream_id").getAsBigInt());
        qore_dbg_bump_cancel_raise_count();
        xsink->raiseException("SANDBOX-LIMIT-TEST", "qore#7247 test: non-pending limit raised after submit");
    }
#endif
    if (!submit_result || *xsink) {
        // the request was handed to the I/O thread and its wait was then ended by a cancellation, an
        // interrupt or a sandbox limit.  A memory limit does not stay pending (the use may be back under the
        // limit), so without this the request would be replayed — by the caller after a failed opportunistic
        // HTTP/3 upgrade, and by request() below through *retry when the connection is also found closed — and
        // the raised error dropped.  The peer may process it, so it is reported as submitted and, like a
        // cancellation, not repeated here, with its error kept.  A connection merely found closed before the
        // submit does not raise, and is still repeated (qore#7247)
        const bool raised_during_submit = qore_get_cancel_raise_count() != raise_count_before_submit;
        if (submitted && raised_during_submit) {
            *submitted = true;
        }
        // A connection that refused the request because it is closed must not
        // stay in the pool: the next checkout would find it, fail the same way
        // and report this connection's stored error as that request's failure.
        // A connection that is merely at its stream limit, or that rejected the
        // request for any other reason, is still healthy and stays pooled.
        // The protocol poll operation publishes its closed error before its callback updates
        // the pooled connection state. A submit in that window must evict and retry too.
        // The error of the submit does not tell this: it can be a state error, or the error that the connection ended
        // with (qore#9677).
        bool closed = conn->isClosed() || isConnectionClosedError(*xsink) || isOperationClosed(*conn)
#ifdef DEBUG
            || (dbg_raise_after_submit == 2)
#endif
            ;
        // also a connection that another thread is closing, which is left to that thread, or that is draining: it
        // refused the request, which a pinned client can send on no other one (qore#9677)
        bool pin_lost = pinned && (closed || conn->isInvalidated() || conn->isDraining());
        // a cancellation of this thread that ended the request is reported as such, and the request is not
        // repeated; likewise a sandbox limit raised during the submit (raised_during_submit), which does not
        // stay pending but still means the request reached the stream
        bool cancelled = replaceErrorWithPendingCancel(*xsink) || isCancelPending() || raised_during_submit;
        if (closed) {
            ExceptionSink evict_xsink;
            b->closeAndEvict(conn, &evict_xsink);
            evict_xsink.clear();
            // a reused connection closed by the peer while it waited in the pool, or found closed at the submit:
            // the request was not sent, so it is repeated whatever its method (qore#7385)
            if (retry && !cancelled) {
                *retry = true;
            }
        }
        if (pin_lost && !cancelled) {
            // the request was not sent, and it can be sent on no other connection (qore#9677)
            xsink->clear();
            raisePinnedClosed(xsink);
        }
        return nullptr;
    }

    // The request is now live on the I/O controller; remember which stream
    // it is so the wait can abandon it if it ends without a response.
    int64_t stream_id = submit_result->getKeyValue("stream_id").getAsBigInt();
    // the request was submitted to a stream: the peer may process it even if the wait below fails (qore#7247)
    if (submitted) {
        *submitted = true;
    }
#ifdef DEBUG
    // a test forces a connection failure after the request was submitted on a stream, so the request may have been
    // processed: it reproduces an opportunistic HTTP/3 upgrade whose POST reached a QUIC stream (qore#7247)
    if (QoreHttpClientDrainDebug::get().takeFailAfterSubmit()) {
        b->abandonRequest(conn, stream_id);
        xsink->raiseException("HTTP3-IDLE-CLOSE", "qore#7247 test: forced failure after submit");
        return nullptr;
    }
#endif

    // Extract the future from the result hash and block on it.
    QoreValue future_v = submit_result->getKeyValue("future");
    if (future_v.getType() != NT_OBJECT) {
        xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
            "submitRequest result missing 'future' key");
        b->abandonRequest(conn, stream_id);
        return nullptr;
    }
    QoreObject* future_obj = const_cast<QoreObject*>(future_v.get<const QoreObject>());
    future_obj->ref();
    std::shared_ptr<HttpClientRequestPhaseState> req_phase = event_sink
        ? event_sink->takeRequestPhaseState(future_obj) : nullptr;

    int effective_timeout = timeout_ms > 0 ? timeout_ms : b->opts_.request_timeout_ms;
    int64_t wait_start_us = event_sink ? q_get_monotonic_us() : 0;
    QoreValue result = progress
        ? q_future_get_http_response(future_obj, effective_timeout, conn, xsink)
        : q_future_get_blocking(future_obj, effective_timeout, xsink);
    future_obj->deref(xsink);

    if (*xsink) {
        if (event_sink && QoreStringDataHelper(xsink->getExceptionErr()) == "FUTURE-TIMEOUT") {
            event_sink->recordTimeoutWarning(q_get_monotonic_us(), wait_start_us, req_phase.get());
        }
        // The wait ended without a response: the thread was cancelled, the
        // request timed out, or the wait was otherwise interrupted.  Leaving
        // the Future pending does NOT stop the request — it is still live on
        // the I/O controller, holding an active stream on a connection that
        // stays in the pool, with the peer still serving an exchange nobody
        // will read.  Abandon it here, while the caller's exception is
        // pending and before the connection reference goes out of scope.
        // A request whose wait timed out reports the state of its HTTP/2 stream or HTTP/1.x close-delimited body first
        // (qore#7826, qore#10081)
        qore_http2_append_request_stream_state(xsink, conn, stream_id);
        qore_http1_append_request_timeout_state(xsink, conn);
        b->abandonRequest(conn, stream_id);
        result.discard(xsink);
        bool closed = isConnectionClosedError(*xsink);
        // a cancellation of this thread that ended the request first (the code that it ends closes the transport,
        // and the request fails with a closed connection, or with a send or receive error when the peer resets it)
        // is reported as such, and the request is not repeated (issue #5793)
        bool cancelled = replaceErrorWithPendingCancel(*xsink);
        if (closed) {
            // a reused connection that was closed by the peer is not used again, and the request is repeated if it
            // is idempotent: it was sent, and the server may have processed it (RFC 9110 section 9.2.2)
            if (retry && qore_http_manager_ops(b).isIdempotentMethod(method)) {
                ExceptionSink evict_xsink;
                b->closeAndEvict(conn, &evict_xsink);
                evict_xsink.clear();
                if (!cancelled) {
                    *retry = true;
                }
            }
        }
        return nullptr;
    }
    conn->setServedRequest();

    // A completed request needed no cleanup: the PromiseAction cleared the
    // active stream count inside the poll op when it ran on the I/O thread,
    // and the reservation was released after the submit.

    if (result.getType() != NT_HASH) {
        result.discard(xsink);
        xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
            "Future returned non-hash result type %d", (int)result.getType());
        return nullptr;
    }
    // The future returns result.refSelf() — a new ref on the SAME hash
    // instance.  If the hash has multiple refs (e.g., the promise still
    // holds one), setKeyValue triggers the uniqueness assertion.  Copy
    // the hash to ensure we have sole ownership before mutating.  The
    // response is held until it is returned: its copy, or a member set
    // below, can fail with std::bad_alloc, and the response is released
    // then (qore#8772)
    ReferenceHolder<QoreHashNode> rv(result.get<QoreHashNode>(), xsink);
    if (!rv->is_unique()) {
        rv = rv->copy();
    }
    // Stamp the response with the actual protocol of the connection that
    // served it.  The C++ multiplex ops (H1/H2/H3) don't set this — the
    // Qore-level stream handles do, but the C++ conn_mgr path doesn't go
    // through Qore.  Callers like send_internal_conn_mgr rely on these
    // fields for isHttp2Active refresh and response-uri generation.
    switch (conn->getProtocol()) {
        case HttpClientProtocol::H2:
            rv->setKeyValue("protocol", new QoreStringNode("h2"), xsink);
            rv->setKeyValue("http_version", new QoreStringNode("2"), xsink);
            break;
        case HttpClientProtocol::H3:
            rv->setKeyValue("protocol", new QoreStringNode("h3"), xsink);
            rv->setKeyValue("http_version", new QoreStringNode("3"), xsink);
            break;
        default:
            rv->setKeyValue("protocol", new QoreStringNode("h1"), xsink);
            break;
    }
    // H2/H3 don't carry a reason phrase; derive it from the status code
    // so the legacy shape has a status_message field.
    if (!rv->getKeyValue("status_message").getType()) {
        int code = (int)rv->getKeyValue("status_code").getAsBigInt();
        if (code > 0) {
            const char* msg = qore_http_client_object_ops::getHttpStatusMessage(code);
            rv->setKeyValue("status_message",
                new QoreStringNode(msg), xsink);
        }
    }
    return rv.release();
}

int64_t HttpClientConnectionManagerBase::requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink) {
    return requestStreaming(method, scheme, host, port, path, headers, body, body_len,
        channel_out, xsink, event_sink, nullptr);
}

int64_t HttpClientConnectionManagerBase::requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink, bool* reused) {
    return requestStreaming(method, scheme, host, port, path, headers, body, body_len, channel_out, xsink,
        event_sink, reused, nullptr);
}

int64_t HttpClientConnectionManagerBase::requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink, bool* reused, HttpClientConnectionBase** conn_out) {
    if (conn_out) {
        *conn_out = nullptr;
    }
    // As in request(): a request whose connection is found closed when the request is submitted, after the
    // connection served a request and waited in the pool, is repeated once on a new connection, whatever its method,
    // as it was never sent (RFC 9110 section 9.2.2, qore#7385).  The close of a pooled connection becomes visible to
    // the pool only when it has been marked closed, which can happen between the checkout of the connection and the
    // submit, without an error of its own when the connection was ended by an idle timeout.
    for (int attempt = 0; ; ++attempt) {
        bool retry = false;
        int64_t rv = qore_http_manager_ops(this).requestStreamingOnce(method, scheme, host, port, path, headers, body, body_len, channel_out,
            xsink, event_sink, reused, !attempt ? &retry : nullptr, conn_out);
        if (!retry) {
            // a request that has been repeated is not repeated again by the caller
            if (attempt && reused) {
                *reused = false;
            }
            return rv;
        }
        assert(rv < 0);
        xsink->clear();
    }
}

int64_t qore_http_manager_ops::requestStreamingOnceImpl(HttpClientConnectionManagerBase* b, const char* method, const char* scheme, const char* host, int port, const char* path, const QoreHashNode* headers, const void* body, size_t body_len, QoreChannel*& channel_out, ExceptionSink* xsink, HttpClientEventSink* event_sink, bool* reused, bool* retry, HttpClientConnectionBase** conn_out, HttpClientConnectionBase* pinned) {
    assert(!pinned || !retry);
    HttpClientConnectionBase* conn = pinned
        ? qore_http_manager_ops(b).acquirePinned(pinned, host, port, !strcmp(scheme, "https"), false, xsink)
        : qore_http_manager_ops(b).acquireConnectionRefForSink(scheme, host, port, false, event_sink, xsink);
    if (!conn || *xsink) {
        return -1;
    }

    if (reused) {
        *reused = conn->hasServedRequest();
    }
    // a request on a connection that has not served one fails for a reason of its own and is not repeated
    if (retry && !conn->hasServedRequest()) {
        retry = nullptr;
    }
    // a strong reference for the duration of the call, returned by the acquire: evicting the connection below
    // releases the pool's reference, and the I/O thread can release the connection's own at any time
    ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
    // the stream reservation that the acquire took for this request is given back once, after the submit, whatever
    // its result, with the manager's releaseConnection(), the counterpart of its acquire (qore#7309)
    ManagerStreamReservation reservation(b, conn);

    // see requestOnceImpl(): a non-pending sandbox limit (ex: a memory limit) raised while the request waits to
    // be handed to the I/O thread leaves the submit failing after the request reached the stream; the raise
    // count tells it apart from a connection merely found closed (qore#7247)
    const unsigned raise_count_before_submit = qore_get_cancel_raise_count();
    int64_t stream_id = conn->submitRequestStreaming(method, path, headers,
        body, body_len, channel_out, xsink, event_sink);
    // as in requestOnce(): released before a repeat of the request acquires another reservation
    reservation.release();
#ifdef DEBUG
    // see requestOnceImpl(): a test turns the streaming submit into a failure after the request reached a stream
    const int dbg_raise_after_submit = (!*xsink && stream_id >= 0)
        ? QoreHttpClientDrainDebug::get().takeRaiseAfterSubmit()
        : 0;
    if (dbg_raise_after_submit) {
        b->abandonRequest(conn, stream_id);
        qore_dbg_bump_cancel_raise_count();
        xsink->raiseException("SANDBOX-LIMIT-TEST",
            "qore#7247 test: non-pending limit raised after streaming submit");
    }
#endif
    if (*xsink || stream_id < 0) {
        // As in requestOnce(): a connection that refused the request because it is closed must not stay in the
        // pool.  The protocol poll operation publishes its closed error before its callback marks the pooled
        // connection closed, so a submit in that window fails while the connection still looks reusable; without
        // the eviction, the repeat of the request can be handed the same dead connection, fail the same way and
        // be reported as final.
        bool closed = conn->isClosed() || (*xsink && isConnectionClosedError(*xsink)) || isOperationClosed(*conn)
#ifdef DEBUG
            || (dbg_raise_after_submit == 2)
#endif
            ;
        // see requestOnceImpl()
        bool pin_lost = pinned && (closed || conn->isInvalidated() || conn->isDraining());
        // a cancellation of this thread that ended the request is reported as such, and the request is not
        // repeated; likewise a sandbox limit raised during the submit, which does not stay pending but still
        // means the request reached the stream (qore#7247)
        bool cancelled = replaceErrorWithPendingCancel(*xsink) || isCancelPending()
            || (qore_get_cancel_raise_count() != raise_count_before_submit);
        if (closed) {
            ExceptionSink evict_xsink;
            b->closeAndEvict(conn, &evict_xsink);
            evict_xsink.clear();
            // a reused connection closed while it waited in the pool, with or without an error of its own
            if (retry && !cancelled) {
                *retry = true;
            }
        }
        if (pin_lost && !cancelled) {
            // the request was not sent, and it can be sent on no other connection (qore#9677)
            xsink->clear();
            raisePinnedClosed(xsink);
        }
        return -1;
    }
    // the response is read from the channel by the caller; a connection that a request has been submitted on is
    // treated as a reused connection by the next request
    conn->setServedRequest();

    // the connection stays in the pool; the active stream count tracks the request in progress
    // the caller abandons the request on the connection if it stops reading the response before it ends
    if (conn_out) {
        conn->ref();
        *conn_out = conn;
    }
    return stream_id;
}
