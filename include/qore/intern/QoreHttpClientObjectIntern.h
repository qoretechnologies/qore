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
        is_unix = false;

    DLLLOCAL con_info(const con_info& old) : port(old.port), host(old.host), path(old.path),
            unix_urlencoded_path(old.unix_urlencoded_path), username(old.username), password(old.password),
            ssl(old.ssl), is_unix(old.is_unix) {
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

        return (*this);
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

    //! Percent-decodes the user name or the password of a URL (RFC 3986 section 3.2.1; qore#9200)
    /** User information without a '%' character is kept as it is, byte for byte, as before.  Otherwise it is decoded
        as decode_url() decodes it: the text is converted from the encoding of the URL to UTF-8, then each '%' with
        two hexadecimal digits gives the byte that they give ("%25" gives '%'), and a '%' without two hexadecimal
        digits after it is kept; the result must be valid UTF-8.  The
        credentials are written to the header of a Digest or Basic authorization: a line break, NUL or NEL character
        in them, as given or decoded, would add header lines to the request or cut the credentials (qore#9093).  No
        error gives the text of the credentials: the user name is treated as secret as the password is.

        @param str the user name or the password as given in the URL, if any
        @param enc the encoding of the text of the URL
        @param out the decoded value
        @param is_password true for the password, false for the user name
        @param xsink for an HTTP-CLIENT-URL-ERROR exception

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int decode_userinfo(const QoreString* str, const QoreEncoding* enc, std::string& out,
            bool is_password, ExceptionSink* xsink) {
        out.clear();
        if (!str || str->empty()) {
            return 0;
        }
        const char* what = is_password ? "URL password" : "URL user name";
        const char* whats = is_password ? "URL passwords" : "URL user names";
        if (!memchr(str->c_str(), '%', str->size())) {
            if (q_check_http_string(*str, what, whats, "HTTP-CLIENT-URL-ERROR", true, xsink)) {
                return -1;
            }
            out.assign(str->c_str(), str->size());
            return 0;
        }
        QoreString decoded(QCS_UTF8);
        {
            // the decoder's message is not given: it can say where an invalid byte is in the credentials
            ExceptionSink decode_sink;
            // the text is taken in the encoding of the URL (QoreURL gives its parts in the default encoding), and
            // converted to UTF-8 before it is decoded
            QoreString src(str->c_str(), str->size(), enc);
            if (decoded.concatDecodeUrl(src, &decode_sink)) {
                decode_sink.clear();
                xsink->raiseException("HTTP-CLIENT-URL-ERROR", "invalid %s: percent-decoding it does not give "
                    "valid UTF-8 text (RFC 3986 section 3.2.1)", what);
                return -1;
            }
        }
        if (q_check_http_string(decoded, what, whats, "HTTP-CLIENT-URL-ERROR", true, xsink)) {
            return -1;
        }
        out.assign(decoded.c_str(), decoded.size());
        return 0;
    }

    //! Appends a user name or a password to a URL, percent-encoding the characters that would end it or be decoded
    /** The user information of a URL is percent-decoded when it is set (see decode_userinfo()), so it is encoded when
        a URL is made from it, which then gives the same credentials (qore#9200)
    */
    DLLLOCAL static void concat_userinfo(QoreString& url, const std::string& str, bool is_password) {
        for (unsigned char c : str) {
            // characters that are not ASCII are kept: a URL in another encoding than UTF-8 can give them
            if (c == '%' || c == '@' || c == '/' || c == '?' || c == '#' || c == '[' || c == ']' || c == '\\'
                    || c <= ' ' || c == 0x7f || (!is_password && c == ':')) {
                url.sprintf("%%%02X", (unsigned)c);
            } else {
                url.concat((char)c);
            }
        }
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
        if (decode_userinfo(url.getUserName(), enc, new_username, false, xsink)
            || decode_userinfo(url.getPassword(), enc, new_password, true, xsink)) {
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

        return 0;
    }

    DLLLOCAL QoreStringNode* get_url(int opts = URL_NORMAL) const {
        QoreStringNode *pstr = new QoreStringNode("http");
        if (ssl) {
            pstr->concat("s://");
        } else {
            pstr->concat("://");
        }
        if (opts & (UC_USERNAME | UC_PASSWORD)) {
            bool has_username_or_password = false;
            if (!username.empty() && (opts & UC_USERNAME)) {
                concat_userinfo(*pstr, username, false);
                has_username_or_password = true;
            }
            if (!password.empty() && (opts & UC_PASSWORD)) {
                pstr->concat(':');
                if (opts & UC_MASK_PASSWORD) {
                    pstr->concat("<masked>");
                } else {
                    concat_userinfo(*pstr, password, true);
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
            // RFC 6874 delimiter "%25", as the URL parser reads it (qore#8789)
            std::string url_host;
            // the host is given by the URL parser (or is the default host), which refuses a zone that no URL can
            // carry; a host that the writer cannot give in a URL that is read back is written as given, with the
            // bytes of an invalid zone percent-encoded, and the result is not checked here, as the URL is only
            // reported
            q_url_append_uri_host(url_host, host.c_str(), host.size());
            pstr->concat(url_host.c_str(), url_host.size());
        }
        if (port && ((!ssl && port != 80) || (ssl && port != 443))) {
            pstr->sprintf(":%d", port);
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
