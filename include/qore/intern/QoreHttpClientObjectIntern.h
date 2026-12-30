/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpClientObjectIntern.h

    Qore Programming Language

    Copyright (C) 2006 - 2026 Qore Technologies, s.r.o.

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

#ifndef QORE_HTTP_CLIENT_OBJECT_INTERN_H_
#define QORE_HTTP_CLIENT_OBJECT_INTERN_H_

#include <cctype>
#include <cstring>
#include <map>
#include <set>

#include "qore/intern/qore_url_authority.h"

// ssl-enabled protocols are stored as negative numbers, non-ssl as positive
#define make_protocol(a, b) ((a) * ((b) ? -1 : 1))
#define get_port(a) ((a) * (((a) < 0) ? -1 : 1))
#define get_ssl(a) (((a) < 0) ? true : false)

//! Parse an HTTP/3 mode string ("disabled"/"auto"/"required" or "0"/"1"/"2")
/** @return the mode constant, or -1 on invalid input
*/
static inline int parseHttp3ModeString(const char* str) {
    if (!qore_ascii_strcasecmp(str, "disabled") || !strcmp(str, "0")) {
        return HTTP3_MODE_DISABLED;
    } else if (!qore_ascii_strcasecmp(str, "auto") || !strcmp(str, "1")) {
        return HTTP3_MODE_AUTO;
    } else if (!qore_ascii_strcasecmp(str, "required") || !strcmp(str, "2")) {
        return HTTP3_MODE_REQUIRED;
    }
    return -1;
}

// protocol map class to recognize user-defined protocols (mostly useful for derived classes)
typedef std::map<std::string, int> prot_map_t;
typedef std::map<std::string, bool, ltstrcase> method_map_t;
typedef std::set<std::string, ltstrcase> strcase_set_t;
// Case-insensitive per RFC 7230 Section 3.2: "each header field consists of a
// case-insensitive field name"
typedef strcase_str_map_t header_map_t;

class QoreHttpClientObject;
class QoreSSLCertificate;
class QoreSSLPrivateKey;

// Transfers the reference to each credential to the HTTP transport during construction.
DLLLOCAL void qore_httpclient_set_owned_credentials(QoreHttpClientObject& client, QoreSSLCertificate* cert,
    QoreSSLPrivateKey* key, const QoreListNode* origins, ExceptionSink* xsink);
DLLLOCAL void qore_httpclient_set_connection_path(QoreHttpClientObject& client, const char* path, ExceptionSink* xsink);
DLLLOCAL void qore_httpclient_set_secure(QoreHttpClientObject& client, bool secure, ExceptionSink* xsink);

struct QoreTlsExporterArgs;

//! The information about a connection that HTTPClient gives (qore#9702)
/** Each function describes one connection and never another one:
    - if the client is persistent: the connection that it is bound to; \c PERSISTENCE-ERROR is raised if that
      connection is closed or takes no more requests, also if this happens during the call
    - otherwise: the connection of the client's own socket (such as after HTTPClient::connectINET());
      \c SOCKET-NOT-OPEN is raised if it is not open, as each request takes a connection from the pool then

    No value is returned only if the connection that is described has none (for example, as it does not use TLS).
*/
DLLLOCAL QoreHashNode* qore_httpclient_get_peer_info(QoreHttpClientObject& client, bool host_lookup,
    ExceptionSink* xsink);
DLLLOCAL QoreHashNode* qore_httpclient_get_socket_info(QoreHttpClientObject& client, bool host_lookup,
    ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_httpclient_get_ssl_cipher_name(QoreHttpClientObject& client, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_httpclient_get_ssl_cipher_version(QoreHttpClientObject& client, ExceptionSink* xsink);
DLLLOCAL QoreStringNode* qore_httpclient_get_alpn_protocol(QoreHttpClientObject& client, ExceptionSink* xsink);
DLLLOCAL QoreObject* qore_httpclient_get_remote_certificate(QoreHttpClientObject& client, ExceptionSink* xsink);
DLLLOCAL BinaryNode* qore_httpclient_get_tls_exporter(QoreHttpClientObject& client, QoreTlsExporterArgs&& args,
    ExceptionSink* xsink);
//! returns -1 if the connection does not use TLS, the server sent no certificate or an exception was raised
DLLLOCAL long qore_httpclient_verify_peer_certificate(QoreHttpClientObject& client, ExceptionSink* xsink);
//! The following functions describe the same connection, but have a value of their own if there is none: false or -1
DLLLOCAL bool qore_httpclient_is_http2(QoreHttpClientObject& client, ExceptionSink* xsink);
DLLLOCAL bool qore_httpclient_is_quic(QoreHttpClientObject& client);
DLLLOCAL int qore_httpclient_get_port(QoreHttpClientObject& client, ExceptionSink* xsink);

//! The case-insensitive regular expression matching the names of HTTP headers that carry credentials
DLLLOCAL extern const char* QORE_HTTP_CREDENTIAL_HEADER_PATTERN;
//! Returns true if the HTTP header carries credentials (see Qore::HTTPClient::isCredentialHeader())
DLLLOCAL bool qore_http_is_credential_header(const char* name, size_t len);
//! Returns true if the HTTP request header is bound to the origin of the request
//! (see Qore::HTTPClient::isOriginBoundHeader())
DLLLOCAL bool qore_http_is_origin_bound_header(const char* name, size_t len);
//! Returns a new hash of the lower-case names of the HTTP headers that always carry credentials
DLLLOCAL QoreHashNode* qore_http_get_credential_headers();

struct con_info {
    int port;
    std::string host,
        path,
        unix_urlencoded_path,
        username,
        password;
    bool ssl = false,
        is_unix = false,
        //! true if the host is given as "<masked>" in a URL for messages (see set_host_masked(); qore#9640)
        host_masked = false;
    //! the URL for messages if the client's own one would show text that get_masked_url() of the URL's text hides
    //! (see set_masked_text(); qore#9640), otherwise empty
    std::string masked_text;
    //! the client's own URL for messages when masked_text was set: masked_text is given only while the client's own
    //! URL for messages is still this one, as it is the text of the URL that the parts were read from (qore#9640)
    std::string masked_own;
    //! true if the origin of a request connection is masked in messages, as get_masked_url() of the reference that
    //! it was read from hides more than its password (qore#9640)
    bool msg_origin_masked = false;
    //! true if the request target is masked in messages, as it can hold such text of a relative reference (qore#9640)
    bool msg_target_masked = false;

    DLLLOCAL con_info(const con_info& old) : port(old.port), host(old.host), path(old.path),
            unix_urlencoded_path(old.unix_urlencoded_path), username(old.username), password(old.password),
            ssl(old.ssl), is_unix(old.is_unix), host_masked(old.host_masked),
            masked_text(old.masked_text), masked_own(old.masked_own), msg_origin_masked(old.msg_origin_masked),
            msg_target_masked(old.msg_target_masked) {
    }

    DLLLOCAL con_info(int n_port = 0) : port(n_port) {
    }

    DLLLOCAL con_info& operator=(const con_info& other) {
        port = other.port;
        host = other.host;
        path = other.path;
        unix_urlencoded_path = other.unix_urlencoded_path;
        username = other.username;
        password = other.password;
        ssl = other.ssl;
        is_unix = other.is_unix;
        host_masked = other.host_masked;
        masked_text = other.masked_text;
        masked_own = other.masked_own;
        msg_origin_masked = other.msg_origin_masked;
        msg_target_masked = other.msg_target_masked;

        return (*this);
    }

    //! Sets whether the host is given as "<masked>" in a URL for messages, after set_url() with the text of the URL
    /** A host that can hold credentials (qore_msg_host_masked()), which the compatibility reading of a URL can take
        from its user information (ex: "user:password" in "http://user:password:3128/"), is masked, unless the strict
        reading of the URL gives the same host, which was then not taken from user information (ex: a "socket=" host
        that starts with '[', "socket=%5B%5B::1%5D%5D"), as get_safe_url() does (qore#9640)
    */
    DLLLOCAL void set_host_masked(const char* url_text) {
        host_masked = !host.empty() && qore_msg_host_masked(host);
        if (host_masked && url_text) {
            QoreURL strict_url(url_text, QURL_MODE_STRICT);
            const QoreString* strict_host = strict_url.isValid() ? strict_url.getHost() : nullptr;
            // the hosts are compared with their lengths, as either can hold a NUL character
            host_masked = !strict_host || host != std::string(strict_host->c_str(), strict_host->size());
        }
        masked_text.clear();
        masked_own.clear();
        msg_origin_masked = false;
        msg_target_masked = false;
    }

    //! Returns true if get_masked_url() of the text of a URI reference hides more than its password (qore#9640)
    /** The password is the one that the strict reading finds; a reference that it refuses has none, so any text that
        get_masked_url() hides is more; an empty text hides nothing
    */
    DLLLOCAL static bool ref_hides_more(const std::string& ref) {
        // without an '@' there is no user information
        if (ref.find('@') == std::string::npos) {
            return false;
        }
        QoreURL url(ref.c_str(), QURL_MODE_STRICT);
        std::string masked;
        return q_url_masked_text_hides_more(ref, url.isValid() ? url.getPassword() : nullptr, masked);
    }

    //! Returns true if the origin of the connection is masked in a message, as the text of the URL or of the
    //! reference that it was read from hides more than its password in get_masked_url() (qore#9640)
    DLLLOCAL bool msg_origin_hidden() const {
        return !masked_text.empty() || msg_origin_masked;
    }

    //! Returns true if get_masked_url() hides text of a request target; checked with an origin, as in a URL, so that
    //! an ordinary target (ex: "/login?next=http://k/x") is not taken for a URL of its own (qore#9640)
    DLLLOCAL static bool target_hides_more(const std::string& target) {
        return target.find('@') != std::string::npos
            && ref_hides_more((!target.empty() && target[0] == '/' ? "http://h" : "http://h/") + target);
    }

    //! Sets the URL for messages from the text of the URL, after all parts of the connection are set from it
    /** The URL for messages is the result of get_masked_url() of the text if the client's own one, rebuilt from the
        parts that the client read, would show more of the text than get_masked_url() shows
        (q_url_masked_text_hides_more(); ex: "http://<masked>:8080/SECRET@host" for "http:user:8080/SECRET@host",
        whose result of get_masked_url() is "<masked>"); a URL set without its text has no such URL for messages
        (qore#9640)

        @param url_text the text of the URL that the client read
        @param raw_password the raw password that the client found in the URL, as QoreURL::getPassword() gives it
    */
    DLLLOCAL void set_masked_text(const char* url_text, const QoreString* raw_password) {
        assert(url_text);
        masked_text.clear();
        masked_own.clear();
        std::string masked;
        if (q_url_masked_text_hides_more(url_text, raw_password, masked)) {
            SimpleRefHolder<QoreStringNode> own(get_own_url(URL_MASK_PASSWORD));
            masked_own.assign(own->c_str(), own->size());
            masked_text = std::move(masked);
        }
    }

    DLLLOCAL bool has_url() const {
        return !host.empty();
    }

    //! returns true if the host reads as a decimal number: digits with an optional sign and spaces around them
    /** strtol() read a host with spaces before the number and a sign as a port; a host with spaces after the number
        was a host name, which can never be resolved, and is refused as well
    */
    DLLLOCAL static bool host_is_number(const std::string& h) {
        size_t start = 0;
        size_t end = h.size();
        while (start < end && qore_isspace(h[start])) {
            ++start;
        }
        while (end > start && qore_isspace(h[end - 1])) {
            --end;
        }
        if (start < end && (h[start] == '+' || h[start] == '-')) {
            ++start;
        }
        if (start == end) {
            return false;
        }
        for (size_t i = start; i < end; ++i) {
            if (h[i] < '0' || h[i] > '9') {
                return false;
            }
        }
        return true;
    }

    //! Sets the connection from a URL
    /** @param url the URL
        @param port_set set to true if the URL gives the port
        @param xsink for exceptions
        @param enc the encoding of the text of the URL, in which its user information is decoded (qore#9200)
    */
    DLLLOCAL int set_url(QoreURL& url, bool& port_set, ExceptionSink* xsink, const QoreEncoding* enc = QCS_DEFAULT) {
        port = 0;
        is_unix = false;
        unix_urlencoded_path.clear();
        if (url.getPort()) {
            port = url.getPort();
            port_set = true;
        }

        // a host with a NUL character (ex: decoded from "socket=%2Ftmp%2Fa.sock%00.b") would be cut at the NUL
        // character and name another UNIX socket path or host name
        if (url.getHost() && q_check_no_nul(url.getHost()->c_str(), url.getHost()->size(), "URL host",
                "URL hosts", "HTTP-CLIENT-URL-ERROR", xsink)) {
            return -1;
        }
        host = url.getHost() ? url.getHost()->c_str() : "";
        // a host that starts with a '#' or a '?' is no host: the compatibility reading takes the fragment or the query
        // that follows an empty authority for it (ex: "#x" of "http://#x"), where the strict reading has no host; it
        // can never be a host name, so the URL is used as a URL without a host (a proxy URL is refused, qore#9707)
        if (!host.empty() && (host[0] == '#' || host[0] == '?')) {
            host.clear();
        }
        // a host that would be looked up or connected to is refused with a raw '\' or ASCII control character, also
        // when the parser kept it (a string without a scheme, a port or user information, such as "a\b"); the path
        // of a UNIX domain socket is not a host
        if (!host.empty() && (url.getPort() || host[0] != '/')
                && q_url_has_invalid_authority_char(host.data(), host.size())) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "URL %s", q_url_invalid_host_text);
            return -1;
        }

        // an explicit port 0 was read as no port (qore#8710)
        if (url.hasPort() && !url.getPort()) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid URL port 0; the port must be from 1 to 65535");
            return -1;
        }

        // a host that is only a number is a port on the default host (a URL string like "8080"); a host that reads as
        // a number with a sign or spaces, or with a value out of range, is refused: before, strtol() took it as a port
        // without a range check and cut it to an int (qore#8710)
        if (!url.getPort() && host_is_number(host)) {
            int val = qore_parse_url_port(host.data(), host.size());
            if (val <= 0) {
                xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid URL host '%s': a host that is a number is "
                    "the port on '%s', which must be a decimal number from 1 to 65535", host.c_str(),
                    HTTPCLIENT_DEFAULT_HOST);
                return -1;
            }
            host = HTTPCLIENT_DEFAULT_HOST;
            port = val;
            port_set = true;
        }

        // the fragment, which QoreURL gives at the end of the path, is never sent (RFC 9110 section 7.1): it is not
        // part of the request target (qore#8827)
        const QoreString* tmp = url.getPath();
        path = tmp ? std::string(tmp->c_str(), strcspn(tmp->c_str(), "#")) : "";
        // the user information is percent-encoded (RFC 3986 section 3.2.1): the user name and the password are
        // decoded here, the one point where the credentials of every URL of the client are read (its URL and its
        // proxy URL; the origin of a redirect and a TLS credential origin are set here too, but a redirect origin
        // never has user information), before they are sent (qore#9200)
        std::string new_username, new_password;
        if (q_decode_url_userinfo(url.getUserName(), enc, new_username, false, "HTTP-CLIENT-URL-ERROR", xsink)
            || q_decode_url_userinfo(url.getPassword(), enc, new_password, true, "HTTP-CLIENT-URL-ERROR", xsink)) {
            return -1;
        }
        // a ':' ends the user-id of a Basic authorization (RFC 7617 section 2), which the client sends without a
        // challenge: a user name with one would send other credentials
        if (new_username.find(':') != std::string::npos) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid URL user name: it has a ':' character after "
                "percent-decoding, which HTTP basic authentication cannot send (RFC 7617)");
            return -1;
        }
        username = std::move(new_username);
        password = std::move(new_password);

        if (username.empty() && !password.empty()) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid authorization credentials: password set without "
                "username");
            return -1;
        }

        if (!username.empty() && password.empty()) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid authorization credentials: username set without "
                "password");
            return -1;
        }

        if (!port && !host.empty() && host[0] == '/') {
            is_unix = true;
            // issue #3474: set URL-encoded path for UNIX domain sockets
            QoreString tmp_host(host);
            QoreString tmp_path;
            tmp_path.concatEncodeUrl(xsink, tmp_host, true);
            if (*xsink) {
                return -1;
            }
            unix_urlencoded_path = tmp_path.c_str();
        }

        // a host that can hold credentials is masked in a URL for messages; the callers that have the text of the URL
        // keep a host that its strict reading gives too (set_host_masked(); qore#9640)
        set_host_masked(nullptr);

        return 0;
    }

    //! Returns the URL of the connection; with UC_MASK_PASSWORD, a URL for messages (qore#9640)
    /** A URL for messages is the result of get_masked_url() of the text of the URL where the client's own one shows
        more (see set_masked_text()), or \c "<masked>" if a part of the connection was changed after the URL was set
        (ex: with setUserPassword() or a path set later), as that result is then the URL of other parts
    */
    DLLLOCAL QoreStringNode* get_url(int opts = URL_NORMAL) const {
        if ((opts & UC_MASK_PASSWORD) && !masked_text.empty()) {
            SimpleRefHolder<QoreStringNode> own(get_own_url(URL_MASK_PASSWORD));
            if (own->size() == masked_own.size() && !memcmp(own->c_str(), masked_own.data(), masked_own.size())) {
                return new QoreStringNode(masked_text.c_str(), masked_text.size(), QCS_DEFAULT);
            }
            return new QoreStringNode("<masked>");
        }
        return get_own_url(opts);
    }

    //! Returns the URL of the connection rebuilt from its parts
    DLLLOCAL QoreStringNode* get_own_url(int opts = URL_NORMAL) const {
        QoreStringNode *pstr = new QoreStringNode("http");
        if (ssl) {
            pstr->concat("s://");
        } else {
            pstr->concat("://");
        }
        if (opts & (UC_USERNAME | UC_PASSWORD)) {
            bool has_username_or_password = false;
            if (!username.empty() && (opts & UC_USERNAME)) {
                q_concat_url_userinfo(*pstr, username, false);
                has_username_or_password = true;
            }
            if (!password.empty() && (opts & UC_PASSWORD)) {
                pstr->concat(':');
                if (opts & UC_MASK_PASSWORD) {
                    pstr->concat("<masked>");
                } else {
                    q_concat_url_userinfo(*pstr, password, true);
                }
                if (!has_username_or_password) {
                    has_username_or_password = true;
                }
            }
            if (has_username_or_password) {
                pstr->concat('@');
            }
        }

        if (!port) {
            // a UNIX domain socket: the path URL-encoded with every reserved character encoded (as set_url() makes it),
            // so that the URL gives exactly the path: a path with "@", "%", ":", "#" or "?" written as it is would be
            // read as user information and another host, as another path, or as a port (issue #7236)
            pstr->concat("socket=");
            if (!unix_urlencoded_path.empty() || host.empty()) {
                pstr->concat(unix_urlencoded_path.c_str());
            } else {
                ExceptionSink xsink;
                QoreString tmp_host(host);
                QoreString tmp_path;
                tmp_path.concatEncodeUrl(&xsink, tmp_host, true);
                if (xsink) {
                    // the path cannot be encoded: no path is given rather than an ambiguous one
                    xsink.clear();
                } else {
                    pstr->concat(tmp_path.c_str());
                }
            }
        } else {
            // issue #7236: an IPv6 address is given in brackets (RFC 3986 section 3.2.2), or the URL is ambiguous: a
            // host "::1:8080" with the default port would be read as host "::1" with port 8080; its zone follows the
            // RFC 6874 delimiter "%25", as the URL parser reads it, also for an IPv6 host in brackets, such as a
            // "socket=" host in brackets, whose zone the parser gives decoded (qore#8789)
            // a URL for messages (with its password masked) gives a host that can hold credentials as "<masked>":
            // the compatibility reading of a URL can take text of its user information, with a password, for the
            // host (ex: "user:password" in "http://user:password:3128/"; qore#9640)
            if ((opts & UC_MASK_PASSWORD) && host_masked) {
                pstr->concat("<masked>");
                if ((!ssl && port != 80) || (ssl && port != 443)) {
                    pstr->sprintf(":%d", port);
                }
            } else {
                // the default port is left out, except after a host with a ':', such as one that the compatibility
                // reading took from user information, which would be read back as a host and a port (ex:
                // "http://u:1234/" for the host "u:1234"; qore#9640)
                std::string url_host;
                q_url_append_host_port(url_host, host.c_str(), host.size(), port, ssl ? 443 : 80);
                pstr->concat(url_host.c_str(), url_host.size());
            }
        }
        if (!path.empty() && (opts & UC_PATH)) {
            if (path[0] != '/') {
                pstr->concat('/');
            }
            pstr->concat(path.c_str());
        }
        return pstr;
    }

    DLLLOCAL void setUserPassword(const char* user, const char* pass) {
        assert(user && pass);
        username = user;
        password = pass;
    }

    DLLLOCAL void clearUserPassword() {
        username.clear();
        password.clear();
    }

    DLLLOCAL void clear() {
        port = 0;
        username.clear();
        password.clear();
        host.clear();
        path.clear();
        unix_urlencoded_path.clear();
        host_masked = false;
        masked_text.clear();
        masked_own.clear();
        msg_origin_masked = false;
        msg_target_masked = false;
        ssl = false;
        is_unix = false;
    }
};

DLLLOCAL extern method_map_t& method_map;
DLLLOCAL extern strcase_set_t& header_ignore;

DLLLOCAL void do_redirect_event(Queue *event_queue, int64 id, const QoreStringNode* loc, const QoreStringNode* msg);
DLLLOCAL void do_event(Queue* event_queue, int64 id, int event);
DLLLOCAL void check_headers(const char* str, int len, bool& multipart, QoreHashNode& ans, const QoreEncoding* enc,
    ExceptionSink *xsink);

#endif
