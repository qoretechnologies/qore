/* -*- indent-tabs-mode: nil -*- */
/*
    QoreURL.cpp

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

#include "qore/Qore.h"
// inet_pton(), AF_INET6 and struct in6_addr from the platform's network headers (arpa/inet.h or ws2tcpip.h)
#include "qore/intern/QoreLibIntern.h"
#include "qore/QoreURL.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreUriReference.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreDiagnosticOutput.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/xxhash.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreIoClassesOps.h"

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// returns true if the text has a digit followed by a '/' or by the end of the text: the text after a ':' is then taken
// for a port and not for a password; this is the answer of the regular expression "[0-9]{1,5}(/|$)" searched in the
// text, which the parser used, as one digit is enough for a match, but without its cost (qore#8827)
static bool q_url_has_port_text(const char* p) {
    for (; *p; ++p) {
        if (*p >= '0' && *p <= '9' && (p[1] == '/' || !p[1])) {
            return true;
        }
    }
    return false;
}

// RFC 3986 section 2.3: an unreserved character (defined below with the other character classes of RFC 3986)
static inline bool uri_is_unreserved(unsigned char c);

// WHATWG-forbidden host code points after percent-decoding (defined below; qore#9545)
static bool q_url_has_invalid_decoded_host_char(const char* str, size_t len);

// fixed error text for a forbidden host code point in a host decoded with QURL_DECODE: names every character that
// q_url_has_invalid_decoded_host_char() refuses and gives no text of the URL (qore#9545)
static const char q_url_invalid_decoded_host_text[] = "has a character in the host that a host cannot have once it is "
    "percent-decoded: control characters, space and '\\', '@', ':', '/', '?', '#', '[', ']', '%', '<', '>', '^' and '|' "
    "are not allowed";

// returns the value of a hexadecimal digit, or -1 if the character is not one
static int q_url_hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// returns true if the zone of an IPv6 address is valid: one or more unreserved characters (RFC 3986 section 2.3:
// ALPHA / DIGIT / "-" / "." / "_" / "~"); this is the one rule for a zone, read after the RFC 6874 delimiter "%25"
// (decoded) or after a single '%' (verbatim), and written by q_url_append_uri_host(): any other byte (ex: a NUL,
// which would cut the host, a control character, a space or a '/', '?', '#' or '@', which would be written as they
// are in a Host header or a CONNECT request line, a '%' or a non-ASCII byte) is no part of an interface name or index
// that a URL can carry, so that every host that the parser gives is written back as a URL that gives the same host
// (qore#8789)
static bool q_url_zone_is_valid(const char* zone, size_t len) {
    if (!len) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        if (!uri_is_unreserved(static_cast<unsigned char>(zone[i]))) {
            return false;
        }
    }
    return true;
}

// decodes the zone that follows the RFC 6874 "%25" delimiter: ZoneID = 1*( unreserved / pct-encoded ), where each
// decoded byte must be an unreserved character too (see q_url_zone_is_valid()); returns -1 if the zone is invalid
static int q_url_decode_zone(const char* p, size_t len, std::string& zone) {
    zone.clear();
    zone.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        char c = p[i];
        if (c == '%') {
            // "%" and two hexadecimal digits
            int hi = i + 2 < len ? q_url_hex_value(p[i + 1]) : -1;
            int lo = hi >= 0 ? q_url_hex_value(p[i + 2]) : -1;
            if (lo < 0) {
                return -1;
            }
            c = static_cast<char>((hi << 4) | lo);
            i += 2;
        }
        zone += c;
    }
    return q_url_zone_is_valid(zone.data(), zone.size()) ? 0 : -1;
}

// the text in the brackets of a host must be an IPv6 address, which can be followed by a '%' and a zone; any other
// text, such as a user name and a password in brackets before a raw '#', would be taken as the host, and given to name
// resolution and in the URLs that are rebuilt from it (qore#8827); a zone after the RFC 6874 delimiter "%25" is
// percent-decoded, any other zone is taken verbatim, as release 2.2.1 took it; the proxy URL parser of the HTTP client
// connection manager uses the same function (qore#8789); a URL whose user name ends with '[' and the start of an IPv6
// address and whose password continues it as an address with an optional zone without a ':' has a valid host here;
// parse_url() refuses such a URL when a raw '#' or '?' comes before the '@' that release 2.2.1 took for the end of the
// user information (see q_url_authority_is_ambiguous())
QoreUrlIpLiteral q_url_parse_ip_literal(const char* p, size_t len, std::string* host) {
    const char* pct = static_cast<const char*>(memchr(p, '%', len));
    size_t addr_len = pct ? static_cast<size_t>(pct - p) : len;
    // inet_pton() reads the address as a C string, which a NUL character would cut
    if (memchr(p, '\0', addr_len)) {
        return QoreUrlIpLiteral::NotIpLiteral;
    }
    std::string addr(p, addr_len);
    struct in6_addr in6;
    if (inet_pton(AF_INET6, addr.c_str(), &in6) != 1) {
        return QoreUrlIpLiteral::NotIpLiteral;
    }
    std::string zone;
    if (pct) {
        const char* z = pct + 1;
        size_t zlen = len - addr_len - 1;
        if (zlen >= 2 && z[0] == '2' && z[1] == '5') {
            // the RFC 6874 delimiter "%25"
            if (q_url_decode_zone(z + 2, zlen - 2, zone)) {
                return QoreUrlIpLiteral::InvalidZone;
            }
        } else {
            // a raw zone must not be empty and cannot have a ':', which no interface name or index has: a password
            // that continues a user name of "[" as an address with a zone would otherwise give a host with the
            // password (qore#8827); the text in the brackets is not an IPv6 address then
            if (!zlen || memchr(z, ':', zlen)) {
                return QoreUrlIpLiteral::NotIpLiteral;
            }
            // otherwise it is taken verbatim, with the rule of a zone after the RFC 6874 delimiter (qore#8789)
            if (!q_url_zone_is_valid(z, zlen)) {
                return QoreUrlIpLiteral::InvalidZone;
            }
            zone.assign(z, zlen);
        }
    }
    if (host) {
        *host = std::move(addr);
        if (pct) {
            *host += '%';
            *host += zone;
        }
    }
    return QoreUrlIpLiteral::Ok;
}

bool q_url_is_ip_literal(const char* p, size_t len) {
    return q_url_parse_ip_literal(p, len) == QoreUrlIpLiteral::Ok;
}

bool q_url_host_has_invalid_zone(const char* host, size_t len) {
    std::string tmp;
    return !q_url_append_uri_host(tmp, host, len);
}

bool q_url_append_uri_host(std::string& out, const char* host, size_t len) {
    // only an IPv6 address, which can be followed by '%' and a zone, is enclosed in brackets; any other host, also a
    // host list with a ':' ("h1:1,h2"), is written as given
    if (!len || host[0] == '[' || !memchr(host, ':', len)) {
        out.append(host, len);
        return true;
    }
    const char* pct = static_cast<const char*>(memchr(host, '%', len));
    size_t addr_len = pct ? static_cast<size_t>(pct - host) : len;
    // inet_pton() reads the address as a C string, which a NUL character would cut: such a host is no IPv6 address,
    // and no URL can carry it
    if (memchr(host, '\0', addr_len)) {
        out.append(host, len);
        return false;
    }
    std::string addr(host, addr_len);
    struct in6_addr in6;
    if (inet_pton(AF_INET6, addr.c_str(), &in6) != 1) {
        out.append(host, len);
        return true;
    }
    out += '[';
    out += addr;
    bool rv = true;
    if (pct) {
        const char* zone = pct + 1;
        size_t zone_len = len - addr_len - 1;
        // the RFC 6874 delimiter, then the zone, which has only unreserved characters if it is valid
        out += "%25";
        if (q_url_zone_is_valid(zone, zone_len)) {
            out.append(zone, zone_len);
        } else {
            // a zone that no URL can carry (the parser and FtpClient::setHostName() never give one; a host set with
            // the C++ API can have one, ex: QoreFtpClient::setHostName()): its bytes that are not unreserved are
            // written percent-encoded, so that none of them can be read as a delimiter of the URL, and the parser
            // refuses it
            static const char hex[] = "0123456789ABCDEF";
            for (size_t i = 0; i < zone_len; ++i) {
                unsigned char c = static_cast<unsigned char>(zone[i]);
                if (uri_is_unreserved(c)) {
                    out += static_cast<char>(c);
                } else {
                    out += '%';
                    out += hex[c >> 4];
                    out += hex[c & 0xf];
                }
            }
            rv = false;
        }
    }
    out += ']';
    return rv;
}

bool q_url_append_bracketed_host_value(std::string& out, const char* host, size_t len) {
    // only a single value "[inner]" of at least "[x]" that ends with ']' is in brackets; a value that starts with "[["
    // is not, as its inner text starts with a bracket, which the writer would give as it is
    if (len <= 2 || host[0] != '[' || host[1] == '[' || host[len - 1] != ']') {
        return false;
    }
    // the inner text is an IPv6 address with an optional raw zone if the writer accepts it and encloses it in
    // brackets; any other inner text (ex: "x", a host list "::1%a]:1,[::2" or an invalid zone) is not written here
    std::string url_host;
    if (!q_url_append_uri_host(url_host, host + 1, len - 2) || url_host.empty() || url_host[0] != '[') {
        return false;
    }
    out += url_host;
    return true;
}

// returns true if the text is an ASCII host name: labels of 1 to 63 letters, digits, '-' and '_' separated by '.',
// which do not start or end with '-', at most 253 characters without one trailing '.', whose last label is not a number
// (all digits, or "0x" and hexadecimal digits), which resolvers can read as a part of an IPv4 address; the rule of
// is_plain_url_host() in the Util module
static bool q_url_is_plain_host_name(const char* host, size_t len) {
    if (len && host[len - 1] == '.') {
        --len;
    }
    if (!len || len > 253) {
        return false;
    }
    size_t start = 0;
    for (size_t i = 0; i <= len; ++i) {
        if (i < len && host[i] != '.') {
            // the unreserved characters without '~'
            if (!uri_is_unreserved(static_cast<unsigned char>(host[i])) || host[i] == '~') {
                return false;
            }
            continue;
        }
        size_t label_len = i - start;
        if (!label_len || label_len > 63 || host[start] == '-' || host[i - 1] == '-') {
            return false;
        }
        if (i < len) {
            start = i + 1;
        }
    }
    // the last label
    const char* p = host + start;
    size_t label_len = len - start;
    bool hex = label_len >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    for (size_t i = hex ? 2 : 0; i < label_len; ++i) {
        if (hex ? q_url_hex_value(p[i]) < 0 : !qore_isdigit(p[i])) {
            return true;
        }
    }
    return false;
}

bool q_url_socket_host_is_valid(const char* host, size_t len, bool has_port) {
    if (!len) {
        return false;
    }
    // the path of a UNIX domain socket, which has no port
    if (host[0] == '/') {
        if (has_port) {
            return false;
        }
        for (size_t i = 0; i < len; ++i) {
            unsigned char c = static_cast<unsigned char>(host[i]);
            if (c < 0x20 || c == 0x7f) {
                return false;
            }
        }
        return true;
    }
    // the C strings below would be cut at a NUL character
    if (memchr(host, '\0', len)) {
        return false;
    }
    bool brackets = len > 2 && host[0] == '[' && host[len - 1] == ']';
    std::string addr(brackets ? host + 1 : host, brackets ? len - 2 : len);
    if (addr.find(':') != std::string::npos) {
        // an IPv6 address, which can be followed by '%' and a zone
        size_t pct = addr.find('%');
        if (pct != std::string::npos) {
            if (!q_url_zone_is_valid(addr.data() + pct + 1, addr.size() - pct - 1)) {
                return false;
            }
            addr.erase(pct);
        }
        struct in6_addr in6;
        return inet_pton(AF_INET6, addr.c_str(), &in6) == 1;
    }
    if (brackets) {
        return false;
    }
    struct in_addr in4;
    return inet_pton(AF_INET, addr.c_str(), &in4) == 1 || q_url_is_plain_host_name(addr.data(), addr.size());
}

void q_url_append_host_value(std::string& out, const char* host, size_t len) {
    if (!q_url_append_bracketed_host_value(out, host, len)) {
        // the result is not checked: the parser refuses a zone that no URL can carry, and a host that the writer
        // cannot give in a URL that is read back is written as given, with the bytes of an invalid zone
        // percent-encoded
        q_url_append_uri_host(out, host, len);
    }
}

void q_url_append_host_port(std::string& out, const char* host, size_t len, int port, int default_port) {
    size_t start = out.size();
    q_url_append_host_value(out, host, len);
    // a host with a ':' is read back as a host and a port unless the port follows it, except when it is written as
    // one host in brackets ("[::1]"), whose ':' are inside them; a host with a stray bracket and a ':' (ex:
    // "u:1234]") is followed by its port too (qore#9640)
    bool in_brackets = out.size() > start + 1 && out[start] == '[' && out.find(']', start) == out.size() - 1;
    bool port_required = !in_brackets && out.find(':', start) != std::string::npos;
    int written_port = (port > 0 && (port != default_port || port_required))
        ? port
        : ((port <= 0 && port_required && default_port > 0) ? default_port : 0);
    if (written_port > 0) {
        out += ':';
        out += std::to_string(written_port);
    }
}

struct qore_url_private {
public:
    QoreStringNode* protocol, *path, *username, *password, *host;
    int port;
    //! true if the URL gives a port, also port 0, which is otherwise the same as no port (qore#8710)
    bool port_given;
    //! true if the host is an IPv6 address in brackets, whose zone has been decoded (qore#8789)
    bool ip_literal_host;
    //! true if the host is a host list with an IPv6 address in brackets (qore#8789)
    bool host_list_ip_literals;
    //! true if the host was given as "socket=" and percent-decoded (qore#8789)
    bool socket_host;
    //! false for a reading that is only compared or masked: a "socket=" host is then taken without the rule of
    //! q_url_socket_host_is_valid(), so that its text is seen also in a URL that is refused; not changed by zero()
    bool check_socket_host = true;

    DLLLOCAL qore_url_private() {
        zero();
    }

    DLLLOCAL ~qore_url_private() {
        reset();
    }

    DLLLOCAL void zero() {
        protocol = path = username = password = host = nullptr;
        port = 0;
        port_given = false;
        ip_literal_host = false;
        host_list_ip_literals = false;
        socket_host = false;
    }

    DLLLOCAL void reset() {
        if (protocol) {
            protocol->deref();
        }
        if (path) {
            path->deref();
        }
        if (username) {
            username->deref();
        }
        if (password) {
            password->deref();
        }
        if (host) {
            host->deref();
        }
    }

    // parses a URL given with its length: a URL with a NUL character is invalid, since it would be parsed cut at the
    // NUL character, and an exception is raised for it if there is an ExceptionSink; the URL is not shown in the
    // exception, as it can contain a password
    DLLLOCAL int parse(const char* url, size_t len, int options, ExceptionSink* xsink) {
        if (xsink ? q_check_secret_no_nul(url, len, "URL", "URLs", "PARSE-URL-ERROR", xsink)
                : q_check_no_nul(url, len)) {
            reset();
            zero();
            return -1;
        }
        return parse(url, options, xsink);
    }

    //! parses the URL in the mode that the options give, or else in the URL parse mode of the caller (qore#8827)
    DLLLOCAL int parse(const char* url, int options = 0, ExceptionSink* xsink = nullptr) {
        int mode = q_url_options_parse_mode(options);
        if (mode < 0) {
            mode = qore_get_url_parse_mode();
        }
        if (mode == QORE_URL_PARSE_STRICT) {
            return parseMode(url, options, true, xsink);
        }
        // the reading of parseCompat() is the result; in the mode Warn, a URL that it accepts and that the strict
        // reading refuses is reported; parseCompat() returns 0 only when it raised no exception, so a URL with an
        // exception (ex: a part whose percent-decoding fails) is not reported
        // a URL that the strict reading accepts is read as it reads it, so it is not reported, and it is not parsed
        // again for the report
        bool strict_reading = false;
        if (!parseCompat(url, options, xsink, strict_reading)) {
            if (mode == QORE_URL_PARSE_WARN && !strict_reading) {
                warnStrictReading(url, options);
            }
            return 0;
        }
        return -1;
    }

    //! parses the URL in the modes Compat and Warn (qore#8827, qore#9640)
    /** -# a URL that the strict reading accepts is read as the strict reading reads it
        -# otherwise a URL whose text before its path (see getTextAuthority()) is an authority that does not give the
           host, port and user information of the compatibility reading of the whole URL, or is no authority but
           names another host than that reading (a host in brackets that is not valid there, a port of digits that
           is not valid), or whose text that the compatibility reading takes for the scheme has an '@', is refused,
           with a fixed message that gives no text of the URL (see compatRefusesTextAuthority())
        -# otherwise the URL is read as %Qore 2 read it

        So the compatibility reading and the strict reading never read one URL differently, and a URL is read with
        another server than the one named by the text before its path only if that text is no authority and none of
        the forms above (ex: "a.example:80;/p?next=http://b.example/", read with the host "b.example" and a scheme
        that is no scheme, or "http://a.example:8o80/x:y@b.example/", read with the host "b.example" and the
        password "8o80/x:y", as a password with a raw '/' was read)
    */
    DLLLOCAL int parseCompat(const char* url, int options, ExceptionSink* xsink, bool& strict_reading) {
        // the strict reading, without the options that decode parts, decides whether the URL is read as it reads it;
        // if it accepts it and the caller gave none of these options, its result is the result (one parse, with no
        // exception, as before the rule); otherwise the URL is parsed again with the options of the caller, whose
        // exceptions are the caller's (ex: URL-ENCODING-ERROR for a part whose percent-decoding fails)
        ExceptionSink strict_sink;
        int form_options = QURL_DECODE | QURL_DECODE_PATH | QURL_KEEP_BRACKETS;
        if (!parseMode(url, options & ~form_options, true, &strict_sink)) {
            assert(!strict_sink);
            strict_reading = true;
            if (!(options & form_options)) {
                return 0;
            }
            return parseMode(url, options, true, xsink);
        }
        // the exceptions of the compatibility reading: passed to the caller's sink if it refuses the URL
        ExceptionSink compat_sink;
        if (parseMode(url, options, false, xsink ? &compat_sink : nullptr)) {
            strict_sink.clear();
            if (xsink) {
                xsink->assimilate(compat_sink);
            }
            return -1;
        }
        // parseMode() fails for every exception (ex: URL-ENCODING-ERROR for a part whose percent-decoding fails,
        // which leaves the other parts), so none is lost here (the independent review of the qore#8827 fix-up, BL2)
        assert(!compat_sink);
        if (compatRefusesTextAuthority(url, options)) {
            reset();
            zero();
            strict_sink.clear();
            if (xsink) {
                // a fixed text that names the way out and gives no text of the URL (qore#9640, issue 3457)
                xsink->raiseException("PARSE-URL-ERROR", "URL has an ambiguous authority: the text before its path "
                    "does not give the same host, port and user information as the whole URL; percent-encode '@', "
                    "'/', '?' and '#' in a user name or a password, and '@' in a path, a query or a fragment, as "
                    "\"%%40\", \"%%2F\", \"%%3F\" and \"%%23\" (ex: user@example.com/token:key@host -> "
                    "user%%40example.com%%2Ftoken:key@host)");
            }
            return -1;
        }
        strict_sink.clear();
        return 0;
    }

    //! parses the URL with the strict reading (\a strict true) or the compatibility reading of %Qore 2
    /** @return -1 if the URL cannot be parsed or if an exception was raised for it (ex: URL-ENCODING-ERROR for a part
        whose percent-decoding fails, which leaves the other parts set), 0 if not; no caller can take a URL with an
        exception for one that was parsed (the independent review of the qore#8827 fix-up, BL2)
    */
    DLLLOCAL int parseMode(const char* url, int options, bool strict, ExceptionSink* xsink) {
        reset();
        zero();
        // the exceptions of this parse are raised in a sink of its own, so that they are seen also if the caller's
        // sink holds an exception already; they are all passed to the caller's sink
        ExceptionSink parse_sink;
        parse_intern(url, options, strict, xsink ? &parse_sink : nullptr);
        // it has an exception only if the caller gave a sink; xsink is tested for the compiler (-Wnonnull)
        if (xsink && parse_sink) {
            xsink->assimilate(parse_sink);
            return -1;
        }
        if (!isValid()) {
            if (xsink && !*xsink) {
                // no text of a URL that is refused is given, also not with its password masked, as the credentials
                // in it cannot be found reliably (qore#8959)
                xsink->raiseException("PARSE-URL-ERROR", "URL cannot be parsed");
            }
            return -1;
        }
        return 0;
    }

    DLLLOCAL bool isValid() const {
        return (host && host->strlen()) || (path && path->strlen());
    }

    // destructive
    DLLLOCAL QoreHashNode* getHash() {
        // held until it is returned: memory that cannot be allocated for a member (std::bad_alloc) frees it with
        // the members that it has (qore#8772)
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclUrlInfo, nullptr), nullptr);
        qore_hash_private* ph = qore_hash_private::get(**h);
        // each value is taken from the URL before it is stored: the hash releases a value whose member cannot be
        // created, which must not be left in the URL too, which releases its values when it is destroyed (qore#8772)
        if (protocol) {
            ph->setKeyValueIntern("protocol", std::exchange(protocol, nullptr));
        }
        if (path) {
            ph->setKeyValueIntern("path", std::exchange(path, nullptr));
        }
        if (username) {
            ph->setKeyValueIntern("username", std::exchange(username, nullptr));
        }
        if (password) {
            ph->setKeyValueIntern("password", std::exchange(password, nullptr));
        }
        if (host) {
            ph->setKeyValueIntern("host", std::exchange(host, nullptr));
        }
        if (port) {
            ph->setKeyValueIntern("port", port);
        }

        return h.release();
    }

private:
    DLLLOCAL void invalidate() {
        if (host) {
            host->deref();
            host = nullptr;
        }
        if (path) {
            path->deref();
            path = nullptr;
        }
    }

    // the strict reading and the compatibility reading of Qore 2 are one parser: each rule of the strict reading that
    // the compatibility reading does not have is a branch on \a strict where it applies (qore#8827)
    DLLLOCAL void parse_intern(const char* buf, int options, bool strict, ExceptionSink* xsink) {
        if (!buf || !buf[0]) {
            return;
        }

        // the URL is not printed, as it can contain a password (qore#6961)
        printd(5, "QoreURL::parse_intern() options: %d strict: %d\n", options, strict);

        // buf is continuously shrinked depending on the part of the string
        // that remains to be processed
        std::string sbuf(buf);

        // strict: the fragment is all from the first '#' (RFC 3986 section 3.5): it holds no scheme, user information,
        // host or port, so it is set aside before they are looked for, and it is given at the end of the path, as it
        // is when a path comes before it; otherwise an '@' or a "://" in the fragment made the text before it the user
        // information or the scheme, so that a fragment could give another host (qore#8827); the compatibility reading
        // reads a '#' as any other character, as Qore 2 did
        std::string fragment;
        if (strict) {
            size_t fragment_start = sbuf.find('#');
            if (fragment_start != std::string::npos) {
                fragment = sbuf.substr(fragment_start);
                sbuf.erase(fragment_start);
            }
        }

        if (parse_parts(sbuf, buf, options, strict, xsink)) {
            return;
        }

        if (!fragment.empty()) {
            if (path) {
                path->concat(fragment.c_str(), fragment.size());
            } else {
                path = new QoreStringNode(fragment.c_str(), fragment.size());
            }
        }

        // perform percent decoding, if required
        if (options & QURL_DECODE_ANY) {
            // percent-decoding a host can reintroduce a backslash, ASCII control character, space, or WHATWG-forbidden
            // host delimiter (ex: "%5C", "%0D%0A", "%2F", "%40", "%3A"); apply the decoded-host check on non-file,
            // non-socket, non-IP-literal hosts (per element for comma-separated host lists, preserving raw bracketed
            // IPv6 literals and at most one raw ":port" per element) while keeping decoded userinfo allowed
            // (qore#9545)
            bool check_decoded_host = host && !socket_host && !ip_literal_host
                && ((protocol && qore_ascii_strcasecmp(protocol->c_str(), "file"))
                    || username || password || port_given);
            // a caller of the C++ API can ask for percent decoding without an ExceptionSink: the exception is then
            // discarded; either way a URL with a string that cannot be decoded is invalid, so that parse() returns -1
            // and isValid() returns false (qore#8789)
            ExceptionSink decode_xsink;
            decodeStrings(options, check_decoded_host, &decode_xsink);
            if (decode_xsink) {
                invalidate();
                if (xsink) {
                    xsink->assimilate(decode_xsink);
                } else {
                    decode_xsink.clear();
                }
                return;
            }
        }

        // the host was checked when it was decoded; it is checked again if the options decoded it once more
        if (socket_host && host && (options & QURL_DECODE_ANY) && checkSocketHost(*host, xsink)) {
            invalidate();
        }
    }

    //! parses the URL without its fragment; returns -1 if the URL cannot be parsed (raising an exception if there is an
    //! ExceptionSink), 0 if not
    DLLLOCAL int parse_parts(std::string& sbuf, const char* buf, int options, bool strict, ExceptionSink* xsink) {
        bool keep_brackets = options & QURL_KEEP_BRACKETS;
        // the offset of sbuf in the URL
        size_t base = 0;

        QoreString* protocol_lwr = nullptr;
        QoreString tmp;

        // a URL with an '@' anywhere, also in its fragment, is not read as a Windows drive or UNC path, as in release
        // 2.2.1: the fragment has been removed from sbuf in the strict reading, and a password with a raw '#' before
        // the '@' that ends the user information would otherwise make the whole URL a path, with the password in it,
        // which then would not be masked (qore#8827); in the compatibility reading, sbuf has the whole URL, and the
        // text of a scheme before an '@' cannot be "file", so this is the check of release 2.2.1 too
        bool has_at = strchr(buf, '@');

        // strict: the text before the first "://" must be a valid scheme (RFC 3986 section 3.1); any other text was
        // taken for the scheme, so that the protocol could hold the user information, and the rest of the URL was read
        // as the host and the path: a client that has a default for a URL without a scheme could then connect to that
        // host without TLS and send it the user information; such a URL is refused, with a fixed message that gives no
        // text of it (qore#8959); the compatibility reading takes any text before the first "://" for the scheme, as
        // Qore 2 did, and the clients refuse a protocol that is not a scheme without giving it
        if (strict && q_url_has_invalid_scheme(sbuf)) {
            if (xsink) {
                xsink->raiseException("PARSE-URL-ERROR", "URL cannot be parsed: %s", q_url_invalid_scheme_text);
            }
            return -1;
        }

        // look for the scheme, move 'pos' after the scheme (protocol) specification
        size_t scheme_end;
        if (strict) {
            scheme_end = q_url_scheme_end(sbuf);
        } else {
            size_t separator = sbuf.find("://");
            scheme_end = separator == std::string::npos ? 0 : separator + 3;
        }
        if (scheme_end) {
            size_t protocol_separator = scheme_end - 3;
            protocol = new QoreStringNode(sbuf.c_str(), protocol_separator);
            if (!(options & QURL_MAINTAIN_CASE)) {
                // convert to lower case
                protocol->tolwr();
                protocol_lwr = protocol;
            } else {
                tmp.set(*protocol);
                tmp.tolwr();
                protocol_lwr = &tmp;
            }
            //printd(5, "QoreURL::parse_intern protocol: %s\n", protocol->c_str());
            sbuf = sbuf.substr(protocol_separator + 3);
            base = protocol_separator + 3;

            // check for special cases with Windows paths
            if (*protocol_lwr == "file") {
                // Windows paths should also be parsed like: file:///c:/dir...
                // https://blogs.msdn.microsoft.com/ie/2006/12/06/file-uris-in-windows/
                // https://en.wikipedia.org/wiki/File_URI_scheme#Windows
                if (sbuf.size() >= 3 &&
                    ((sbuf[0] == '/' || sbuf[0] == '\\')
                        && (qore_isalpha(sbuf[1]) && sbuf[2] == ':'
                            && !qore_isdigit(sbuf[3])))
                    && !has_at) {
                    path = new QoreStringNode(sbuf.c_str() + 1);
                    return 0;
                }
            }
        }

        // if there is no scheme or the scheme is file://, see if the rest of the URL is a Windows UNC path
        if ((!protocol_lwr || *protocol_lwr == "file")
            && (sbuf.size() >= 2
            && ((qore_isalpha(sbuf[0]) && sbuf[1] == ':'
                    && !qore_isdigit(sbuf[2]))
                || (sbuf[0] == '\\' && sbuf[1] == '\\')
                || (sbuf[0] == '/' && sbuf[1] == '/'))
            && !has_at)) {
            path = new QoreStringNode(sbuf.c_str());
            return 0;
        }

        // strict: the authority, with any user information, ends at the first '/' or '?' (RFC 3986 section 3.2; the
        // fragment has been set aside); the user information was taken up to an '@' after a '/' or a '?' when a ':'
        // came before it, so that the text of a path or a query became the user information and the text after the
        // '@' the host, and a client connected to that host (qore#8827)
        // the compatibility reading finds the end of the authority as Qore 2 did (see compatPathStart())
        size_t path_start = strict ? sbuf.find_first_of("/?") : compatPathStart(sbuf);
        if (path_start != std::string::npos) {
            // get pathname if not at EOS
            path = new QoreStringNode(sbuf.c_str() + path_start);
            //printd(5, "QoreURL::parse_intern path: '%s'\n", path->c_str());
            // get copy of hostname string for localized searching and invasive parsing
            sbuf = sbuf.substr(0, path_start);
            //printd(5, "QoreURL::sbuf size: %d\n", sbuf.size());
        }
        // sbuf is the authority now; it ends at a raw '/', '?' or '#' (RFC 3986 section 3.2): when it ends before the
        // '@' that release 2.2.1 took for the end of the user information, the URL is ambiguous, as the text before the
        // '/', '?' or '#' is the host and the port, so that a user name and a password that looks like a port before a
        // raw '/', '?' or '#' were given as the host and the port, in the URLs rebuilt from them, in errors and to name
        // resolution, and taking the user information up to the '@' instead would make the text of a path, a query or
        // a fragment the host; the URL is refused, with a fixed message that gives no text of it; this is checked
        // before the host and the port are read, so that a password with a raw '/' or '?', which Qore 2 read up to
        // the '@' (issues #3457, #4568 and #4673), gets the message that says how to give it, and not the error for a
        // "port" that is the start of the password; a URL with an empty authority (a path only) has no host or port
        // that a user name or a password could be read as; the proxy URL parser of the HTTP client connection manager
        // applies the same rule (qore#8827); the compatibility reading reads the user information up to that '@', as
        // Qore 2 did
        if (strict && !sbuf.empty() && q_url_authority_is_ambiguous(buf, base + sbuf.size())) {
            if (xsink) {
                xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_ambiguous_authority_text);
            }
            reset();
            zero();
            return -1;
        }

        // see if there's a username
        // note that sbuf here has already had the path removed so we can safely do a reverse search for the '@' sign
        size_t username_end = sbuf.rfind('@');
        if (username_end != std::string::npos) {
            // a raw '\' or ASCII control character in user information causes authority differentials with WHATWG and
            // other URL parsers (ex: "https://u:p\@good/" is parsed as host "u:p" and path "/@good/" by WHATWG, while
            // RFC 3986 / Qore took "good" as the host); refuse it with a fixed message that gives no text of the URL
            // (qore#9545)
            if (q_url_has_invalid_authority_char(sbuf.data(), username_end)) {
                if (xsink) {
                    xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_invalid_userinfo_text);
                }
                reset();
                zero();
                return -1;
            }
            // see if there's a password
            size_t pw_start = sbuf.find(':');
            if (pw_start < username_end && pw_start != std::string::npos) {
                password = new QoreStringNode(sbuf.c_str() + pw_start + 1, username_end - (pw_start + 1));
                // set username
                username = new QoreStringNode(sbuf.c_str(), pw_start);
            } else {
                username = new QoreStringNode(sbuf.c_str(), username_end);
            }
            sbuf = sbuf.substr(username_end + 1);
        }
        // else no username, keep processing sbuf

        // see if the "hostname" is enclosed in square brackets, denoting an ipv6 address
        bool ip_literal = false;
        if (!sbuf.empty() && sbuf[0] == '[') {
            ip_literal = true;
            size_t right_bracket = sbuf.find(']');
            if (right_bracket == std::string::npos) {
                if (xsink) {
                    xsink->raiseException("PARSE-URL-ERROR", "URL has an IPv6 address without a closing ']'");
                }
                invalidate();
                return -1;
            }
            // only a port can follow the address
            if (right_bracket + 1 < sbuf.size() && sbuf[right_bracket + 1] != ':') {
                if (xsink) {
                    xsink->raiseException("PARSE-URL-ERROR", "URL has invalid characters after the IPv6 address");
                }
                invalidate();
                return -1;
            }
            // the host is the address, followed by '%' and the zone if there is one, which is decoded after the RFC
            // 6874 delimiter "%25" (qore#8789); this applies in every mode, also in the compatibility reading, which
            // took any other text in brackets for the host, as Qore 2 did: that text never reached the check of a raw
            // '\' or control character in a host below, so that "https://[evil\good]/" had the host "evil\good", which
            // WHATWG parsers read as "evil" (qore#9545), and "http://[user:password]/" a host with user information,
            // and a zone with a ':' was percent-decoded in the host; an IPv6 address and a valid zone have neither
            // character; the proxy URL parser of the HTTP client connection manager reads a host in brackets alike
            // (qore#8827)
            std::string lit;
            if (checkIpLiteral(sbuf.c_str() + 1, right_bracket - 1, &lit, xsink)) {
                invalidate();
                return -1;
            }
            ip_literal_host = true;
            if (keep_brackets) {
                lit.insert(0, 1, '[');
                lit += ']';
            }
            host = new QoreStringNode(lit.c_str(), lit.size());
            sbuf = sbuf.substr(right_bracket + 1);
        }

        // an IPv6 address must be enclosed in brackets (RFC 3986 section 3.2.2): without them, the end of the address
        // and the start of the port cannot be told apart ("http://::1:8080" is "::1" and port 8080, or "::1:8080"), and
        // a host name or an IPv4 address never has a ':'; so a host with a ':' is refused, also in one of the hosts
        // of a URL with several hosts separated by ',', as is a scheme without "//" ("http:host:80"); a UNIX domain
        // socket path is not a host; such a host in brackets must be an IPv6 address, which only a ':' can follow, as
        // the first host must (qore#8827); the compatibility reading has only the rule for a host in brackets, which
        // every mode has, as for the first host (qore#9545, qore#8827), and none of the others, as Qore 2 had none
        if (!ip_literal && qore_ascii_strncasecmp(sbuf.c_str(), "socket=", 7)) {
            size_t start = 0;
            while (true) {
                // a host in brackets ends at its ']', as a raw zone, which is taken verbatim, can have a ','
                size_t right_bracket = sbuf[start] == '[' ? sbuf.find(']', start) : std::string::npos;
                size_t end = sbuf.find(',', right_bracket == std::string::npos ? start : right_bracket);
                size_t len = (end == std::string::npos ? sbuf.size() : end) - start;
                // a '[' or a ']' is a delimiter (RFC 3986 section 2.2) that can only enclose an IPv6 address: in a
                // host that is not in brackets, or after the ']' of one, it is the rest of a user name or a password
                // that has a '[' and an '@', so it is refused with a message that gives no text of the URL
                // (qore#8827)
                // (a host in brackets without a ']' is refused below)
                if (strict && (sbuf[start] != '[' || right_bracket != std::string::npos)) {
                    size_t outside = sbuf[start] == '[' ? right_bracket + 1 : start;
                    if (outside < start + len) {
                        size_t delim = sbuf.find_first_of("[]", outside);
                        if (delim != std::string::npos && delim < start + len) {
                            doBracketOutsideIpLiteralException(xsink);
                            invalidate();
                            return -1;
                        }
                    }
                }
                // the compatibility reading takes a host that is not in brackets as Qore 2 did
                if (strict && len && sbuf[start] != '[') {
                    size_t colon = sbuf.find(':', start);
                    if (colon != std::string::npos && colon < start + len) {
                        size_t colon2 = sbuf.find(':', colon + 1);
                        if (colon2 != std::string::npos && colon2 < start + len) {
                            if (xsink) {
                                xsink->raiseException("PARSE-URL-ERROR", "URL has more than one ':' in a host "
                                    "and port; an IPv6 address must be enclosed in brackets (ex: "
                                    "\"http://[::1]:8080\"), and a scheme must be followed by \"//\"");
                            }
                            invalidate();
                            return -1;
                        }
                    }
                } else if (len && sbuf[start] == '[') {
                    // the same errors as for the first host, in every mode
                    if (right_bracket == std::string::npos) {
                        if (xsink) {
                            xsink->raiseException("PARSE-URL-ERROR", "URL has an IPv6 address without a closing "
                                "']'");
                        }
                        invalidate();
                        return -1;
                    }
                    if (right_bracket + 1 < start + len && sbuf[right_bracket + 1] != ':') {
                        if (xsink) {
                            xsink->raiseException("PARSE-URL-ERROR", "URL has invalid characters after the IPv6 "
                                "address");
                        }
                        invalidate();
                        return -1;
                    }
                    // the host list is given as it is written, with any RFC 6874 zone delimiter (qore#8789)
                    if (checkIpLiteral(sbuf.c_str() + start + 1, right_bracket - start - 1, nullptr, xsink)) {
                        invalidate();
                        return -1;
                    }
                    host_list_ip_literals = true;
                }
                if (end == std::string::npos) {
                    break;
                }
                start = end + 1;
            }
        }

        bool has_port = false;
        // see if there's a port; after an IPv6 address in brackets, all that follows the ":" after the "]" is the
        // port, so that anything else there is refused as a non-numeric port and not dropped (qore#8673); sbuf[0] is
        // that ":" when sbuf is not empty, as only a ":" can follow the "]" (checked above)
        size_t port_start = ip_literal ? (sbuf.empty() ? std::string::npos : 0) : sbuf.rfind(':');
        // the compatibility reading takes a host "::" for the IPv6 address and not for a host ":" and an empty port, as
        // Qore 2 did; the strict reading refused it above, as it has more than one ':'
        if (!strict && port_start == 1 && sbuf[0] == ':') {
            port_start = std::string::npos;
        }
        if (port_start != std::string::npos) {
            // find the end of port data
            if (port_start + 1 == sbuf.size()) {
                if (xsink) {
                    xsink->raiseException("PARSE-URL-ERROR", "URL has an invalid empty port specification");
                }
                invalidate();
                return -1;
            }
            std::string port_str;
            for (size_t i = port_start + 1; i < sbuf.size(); ++i) {
                if (!qore_isdigit(sbuf[i])) {
                    // the port text is not given: it can be the start of a password with a raw '#', '/' or '?',
                    // which ends the authority (qore#8827)
                    if (xsink) {
                        xsink->raiseException("PARSE-URL-ERROR", "URL has an invalid non-numeric character in the "
                            "port specification");
                    }
                    invalidate();
                    return -1;
                }
                port_str += sbuf[i];
            }

            // convert string to a real port
            try {
                port = std::stoi(port_str);
            } catch (const std::out_of_range& e) {
                if (xsink) {
                    doInvalidPortException(xsink);
                }
                invalidate();
                return -1;
            }

            if (port < 0 || port > UINT16_MAX) {
                if (xsink) {
                    doInvalidPortException(xsink);
                }
                invalidate();
                return -1;
            }

            sbuf = sbuf.substr(0, port_start);
            has_port = true;
            port_given = true;
            printd(5, "QoreURL::parse_intern port: %d\n", port);
        }

        // there is no hostname if there is no port specification and
        // no protocol, username, or password -- just a relative path
        if (!host && !sbuf.empty()) {
            // see if the hostname is in the form "socket=xxxx" in which case we interpret as a UNIX domain socket
            if (!qore_ascii_strncasecmp(sbuf.c_str(), "socket=", 7)) {
                host = new QoreStringNode;
                host->concatDecodeUrl(sbuf.c_str() + 7);
                socket_host = true;
                if (checkSocketHost(*host, xsink)) {
                    invalidate();
                    return -1;
                }
            } else if (!has_port && !protocol && !username && !password && path) {
                path->replace(0, 0, sbuf.c_str());
            } else {
                // a raw '\' or ASCII control character in a non-file host causes authority differentials with WHATWG
                // and other URL parsers (ex: "https://evil\good/" is parsed as host "evil" and path "/good/" by
                // WHATWG); preserve file:// paths and bare scheme-less strings without userinfo or a port (ex:
                // "\hostname") (qore#9545)
                if (((protocol_lwr && *protocol_lwr != "file") || username || password || has_port)
                        && q_url_has_invalid_authority_char(sbuf.data(), sbuf.size())) {
                    if (xsink) {
                        xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_invalid_host_text);
                    }
                    invalidate();
                    return -1;
                }
                // set hostname
                //printd(5, "QoreURL::parse_intern host: %s\n", sbuf.c_str());
                host = new QoreStringNode(sbuf.c_str());
            }
        }
        return 0;
    }

    DLLLOCAL void decodeStrings(int options, bool check_decoded_host, ExceptionSink* xsink) {
        if (username && !username->empty()) {
            SimpleRefHolder<QoreStringNode> holder(username);
            username = decodeString(username, xsink);
        }
        if (password && !password->empty()) {
            SimpleRefHolder<QoreStringNode> holder(password);
            password = decodeString(password, xsink);
        }
        // the zone of an IPv6 address in brackets has been decoded after the RFC 6874 delimiter, and a raw zone is
        // taken verbatim, so the host is not decoded again: "%2525" would give "%" (qore#8789)
        if (host && !host->empty() && !ip_literal_host) {
            SimpleRefHolder<QoreStringNode> holder(host);
            if (check_decoded_host && memchr(host->c_str(), ',', host->size())) {
                // comma-separated host list: decode and validate each element individually, preserving raw bracketed
                // IPv6 literals (already validated by checkIpLiteral()) and at most one raw ":port" per element as
                // parse_parts() allows (qore#8789, qore#9545)
                host = decodeAndCheckHostList(host, xsink);
            } else {
                // the IPv6 hosts of a host list are not decoded either, as a single IPv6 host is not: a raw zone of
                // hexadecimal digits ("[fe80::1%00]") would be decoded to another zone, or to a NUL, control or
                // delimiter character, and a zone after "%25" to a zone after a single '%' that is read differently
                // (qore#8789)
                host = host_list_ip_literals ? decodeHostList(host, xsink) : decodeString(host, xsink);
                if (host && check_decoded_host
                        && q_url_has_invalid_decoded_host_char(host->c_str(), host->size())) {
                    xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_invalid_decoded_host_text);
                    host->deref();
                    host = nullptr;
                }
            }
        }
        if ((options & QURL_DECODE_PATH) && path && !path->empty()) {
            SimpleRefHolder<QoreStringNode> holder(path);
            path = decodeString(path, xsink);
        }
    }

    static int decodeAndCheckHostPart(const char* part, size_t part_len, const QoreEncoding* enc,
            QoreStringNode* out, ExceptionSink* xsink) {
        if (!part_len) {
            return 0;
        }
        QoreString raw(part, part_len, enc);
        QoreString decoded(QCS_UTF8);
        if (decoded.concatDecodeUrl(raw, xsink)) {
            return -1;
        }
        if (q_url_has_invalid_decoded_host_char(decoded.c_str(), decoded.size())) {
            xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_invalid_decoded_host_text);
            return -1;
        }
        out->concat(&decoded, xsink);
        return *xsink ? -1 : 0;
    }

    // decodes and validates a comma-separated host list element by element:
    // - raw bracketed IPv6 literals "[...]" are copied verbatim (already validated by checkIpLiteral() in parse_parts())
    // - at most one raw ":port" per element is allowed (as parse_parts() allows), with the host and port parts decoded
    //   and checked separately against q_url_has_invalid_decoded_host_char()
    // - percent-encoded delimiters (ex: "%2F", "%3A", "%40", "%5B", "%5D", "%5C", "%0D") in any element are refused
    //   (qore#8789, qore#9545)
    static QoreStringNode* decodeAndCheckHostList(QoreStringNode* str, ExceptionSink* xsink) {
        assert(xsink);
        QoreStringNodeHolder decoded_str(new QoreStringNode(QCS_UTF8));
        const char* p = str->c_str();
        size_t len = str->size();
        size_t start = 0;
        while (true) {
            if (start > 0) {
                decoded_str->concat(',');
            }
            const char* right_bracket = (start < len && p[start] == '[')
                ? static_cast<const char*>(memchr(p + start, ']', len - start))
                : nullptr;
            size_t search_from = right_bracket ? static_cast<size_t>(right_bracket - p) + 1 : start;
            const char* comma = static_cast<const char*>(memchr(p + search_from, ',', len - search_from));
            size_t end = comma ? static_cast<size_t>(comma - p) : len;

            if (right_bracket) {
                size_t lit_end = static_cast<size_t>(right_bracket - p) + 1;
                decoded_str->concat(p + start, lit_end - start);
                if (lit_end < end) {
                    // parse_parts() guarantees only a ':' can follow ']' in a host list element
                    assert(p[lit_end] == ':');
                    decoded_str->concat(':');
                    if (decodeAndCheckHostPart(p + lit_end + 1, end - (lit_end + 1), str->getEncoding(),
                            *decoded_str, xsink)) {
                        return nullptr;
                    }
                }
            } else if (end > start) {
                const char* colon = static_cast<const char*>(memchr(p + start, ':', end - start));
                if (colon) {
                    size_t colon_pos = static_cast<size_t>(colon - p);
                    if (decodeAndCheckHostPart(p + start, colon_pos - start, str->getEncoding(),
                            *decoded_str, xsink)) {
                        return nullptr;
                    }
                    decoded_str->concat(':');
                    if (decodeAndCheckHostPart(p + colon_pos + 1, end - (colon_pos + 1), str->getEncoding(),
                            *decoded_str, xsink)) {
                        return nullptr;
                    }
                } else {
                    if (decodeAndCheckHostPart(p + start, end - start, str->getEncoding(),
                            *decoded_str, xsink)) {
                        return nullptr;
                    }
                }
            }

            if (!comma) {
                break;
            }
            start = end + 1;
        }
        return decoded_str.release();
    }

    // decodes the text of a host list outside the brackets of its IPv6 hosts, which are given as written (qore#8789)
    static QoreStringNode* decodeHostList(QoreStringNode* str, ExceptionSink* xsink) {
        assert(xsink);
        QoreStringNodeHolder decoded_str(new QoreStringNode(QCS_UTF8));
        const char* p = str->c_str();
        size_t len = str->size();
        size_t i = 0;
        while (i < len) {
            const char* left = static_cast<const char*>(memchr(p + i, '[', len - i));
            size_t text_end = left ? static_cast<size_t>(left - p) : len;
            if (text_end > i) {
                QoreString text(p + i, text_end - i, str->getEncoding());
                if (decoded_str->concatDecodeUrl(text, xsink)) {
                    return nullptr;
                }
            }
            if (!left) {
                break;
            }
            // the parser checked that each '[' of a host list starts an IPv6 host that ends at a ']'; without one, the
            // rest of the host is copied as written
            const char* right = static_cast<const char*>(memchr(left, ']', len - text_end));
            size_t lit_end = right ? static_cast<size_t>(right - p) + 1 : len;
            decoded_str->concat(left, lit_end - text_end);
            i = lit_end;
        }
        return decoded_str.release();
    }

    static QoreStringNode* decodeString(QoreStringNode* str, ExceptionSink* xsink) {
        assert(xsink);
        QoreStringNodeHolder decoded_str(new QoreStringNode(QCS_UTF8));
        decoded_str->concatDecodeUrl(*str, xsink);
        return *xsink ? nullptr : decoded_str.release();
    }

    // checks a decoded "socket=" host: an IPv6 address, also one in brackets, must have a valid zone, as a host that
    // the parser gives is written back in a URL with its zone after the RFC 6874 delimiter "%25" (qore#8789), a host
    // with a ':' and a NUL character before any '%' is refused, and the host must be the absolute path of a UNIX domain
    // socket, without a port, or a plain host name or an IP address (see q_url_socket_host_is_valid()); returns -1 and
    // raises an exception if there is an ExceptionSink if the host is not valid, 0 if it is
    int checkSocketHost(const QoreString& h, ExceptionSink* xsink) const {
        const char* p = h.c_str();
        size_t len = h.size();
        // only a host of at least "[x]" that ends with ']' is in brackets
        if (len > 2 && p[0] == '[' && p[len - 1] == ']') {
            ++p;
            len -= 2;
        }
        if (!q_url_host_has_invalid_zone(p, len)) {
            if (!check_socket_host || q_url_socket_host_is_valid(h.c_str(), h.size(), port_given)) {
                return 0;
            }
            if (xsink) {
                xsink->raiseException("PARSE-URL-ERROR", "URL %s", q_url_invalid_socket_host_text);
            }
            return -1;
        }
        const char* pct = static_cast<const char*>(memchr(p, '%', len));
        if (memchr(p, '\0', pct ? static_cast<size_t>(pct - p) : len)) {
            if (xsink) {
                xsink->raiseException("PARSE-URL-ERROR", "URL has a host with a ':' and a NUL character, which no URL "
                    "can carry");
            }
        } else {
            doInvalidZoneException(xsink);
        }
        return -1;
    }

    // checks the text in the brackets of a host, and gives the host in host if it is not null; returns -1 and raises
    // an exception if there is an ExceptionSink if the text is not valid, 0 if it is
    static int checkIpLiteral(const char* p, size_t len, std::string* host, ExceptionSink* xsink) {
        QoreUrlIpLiteral rc = q_url_parse_ip_literal(p, len, host);
        if (rc == QoreUrlIpLiteral::Ok) {
            return 0;
        }
        if (rc == QoreUrlIpLiteral::InvalidZone) {
            doInvalidZoneException(xsink);
        } else {
            doInvalidIpLiteralException(xsink);
        }
        return -1;
    }

    // the URL and the host are not given: the text in the brackets can be the start of a password before a raw '#',
    // '/' or '?', which ends the authority (qore#8827)
    static void doInvalidIpLiteralException(ExceptionSink* xsink) {
        if (xsink) {
            xsink->raiseException("PARSE-URL-ERROR", "URL has a host in brackets that is not an IPv6 address; a host "
                "in brackets must be an IPv6 address, which can be followed by '%%' and a zone without a ':' (ex: "
                "\"http://[::1]:8080\", \"http://[fe80::1%%25eth0]\")");
        }
    }

    // the URL and the zone are not given (qore#8789)
    static void doInvalidZoneException(ExceptionSink* xsink) {
        if (xsink) {
            xsink->raiseException("PARSE-URL-ERROR", "%s", q_url_invalid_zone_text);
        }
    }

    // the URL and the host are not given: the host can hold the rest of a user name or a password (qore#8827)
    static void doBracketOutsideIpLiteralException(ExceptionSink* xsink) {
        if (xsink) {
            xsink->raiseException("PARSE-URL-ERROR", "URL has a '[' or ']' in a host that is not an IPv6 address in "
                "brackets; a '[' or ']' can only enclose an IPv6 address (ex: \"http://[::1]:8080\"), and one in a "
                "user name or a password must be given as \"%%5B\" or \"%%5D\"");
        }
    }

    static void doInvalidPortException(ExceptionSink* xsink) {
        xsink->raiseException("PARSE-URL-ERROR", "URL has an invalid port value; it must be between 0 and 65535");
    }

    //! returns the offset of the path in the URL after its scheme as Qore 2 found it, or std::string::npos
    /** The compatibility reading (qore#8827): the user information ends at the first '@' after the first ':' unless
        the text after that ':' looks like a port (a digit before a '/' or the end), and the path starts at the first
        '/', or else '?', after that, unless a ':' and an '@' follow it (issue #3457), so that a password can have a
        raw '/', '?' or '#'; q_url_legacy_userinfo() follows the same steps to find the password for masking
    */
    static size_t compatPathStart(const std::string& sbuf) {
        size_t path_start = sbuf.find(':');
        if (path_start != std::string::npos && path_start) {
            // ignore if this is the port separator
            if (!q_url_has_port_text(sbuf.c_str() + path_start + 1)) {
                path_start = sbuf.find('@', path_start + 1);
            } else if (sbuf.find('@', path_start + 1) == std::string::npos) {
                // ignore if there is no subsequent '@' sign
                path_start = std::string::npos;
            }
        }
        if (path_start == std::string::npos) {
            path_start = 0;
        }

        path_start = sbuf.find('/', path_start);
        if (path_start == std::string::npos) {
            path_start = sbuf.find('?');
        }
        if (path_start != std::string::npos) {
            // issue #3457: make sure there are no ':' and '@' signs after this mark
            size_t char_pos = sbuf.find(':', path_start + 1);
            if (char_pos != std::string::npos) {
                size_t char_pos2 = sbuf.find('@', path_start + 1);
                if (char_pos2 != std::string::npos) {
                    if (char_pos2 > char_pos) {
                        char_pos = char_pos2;
                    }
                    path_start = sbuf.find('/', char_pos + 1);
                    if (path_start == std::string::npos) {
                        path_start = sbuf.find('?', char_pos + 1);
                    }
                }
            }
        }
        return path_start;
    }

    //! returns the text authority of a URL: the text after the first "://" if the text before it has none of '/',
    //! '?', '#', '@' and ':' (the compatibility reading takes any such text for the scheme, also one that is not valid
    //! by RFC 3986, as "my_app", or an empty one), otherwise from the start of the URL, up to the first '/', '?' or '#'
    /** @param url the URL
        @param prefix the text up to and with that "://", or "http://" if the text authority starts at the start of
        the URL, to parse the authority with
        @param authority the text authority
        @param rest the text of the URL after the authority
    */
    static void getTextAuthority(const std::string& url, std::string& prefix, std::string& authority,
            std::string& rest) {
        size_t start = 0;
        size_t sep = url.find("://");
        if (sep != std::string::npos && url.find_first_of("/?#@:") >= sep) {
            start = sep + 3;
        }
        size_t end = url.find_first_of("/?#", start);
        prefix = start ? url.substr(0, start) : std::string("http://");
        authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
        rest = end == std::string::npos ? std::string() : url.substr(end);
    }

    //! returns true if the strings are both missing or equal
    static bool sameText(const QoreStringNode* a, const QoreStringNode* b) {
        if (!a || !b) {
            return !a && !b;
        }
        return a->size() == b->size() && !memcmp(a->c_str(), b->c_str(), a->size());
    }

    //! returns true if the host, the port and the user information of two readings are the same text
    static bool sameServerText(const qore_url_private& a, const qore_url_private& b) {
        return sameText(a.host, b.host) && a.port == b.port && sameText(a.username, b.username)
            && sameText(a.password, b.password);
    }

    //! returns 1 if \a authority, given with \a prefix and a "/", is an authority with a host in the compatibility
    //! reading that gives another host, port or user information than \a compat, 0 if it gives the same, and -1 if it
    //! is no authority with a host in that reading
    static int authorityDiffers(const std::string& prefix, const std::string& authority,
            const qore_url_private& compat, int options) {
        qore_url_private text;
        text.check_socket_host = false;
        if (text.parseMode((prefix + authority + "/").c_str(), options, false, nullptr)
                || !text.host || !text.host->size()) {
            return -1;
        }
        return sameServerText(text, compat) ? 0 : 1;
    }

    //! returns true if the host of \a compat is not the text \a host
    static bool otherHost(const qore_url_private& compat, const std::string& host) {
        return compat.host->size() != host.size() || memcmp(compat.host->c_str(), host.data(), host.size());
    }

public:
    //! returns true if the compatibility reading of a URL that the strict reading refuses is refused by the rule of
    //! its text authority (qore#9640; see parseCompat())
    /** The text authority is given by getTextAuthority(); the URL is refused if this text, followed by a '/':
        - is an authority with a host in the compatibility reading that gives another host, port or user information
          than the compatibility reading of the URL (an authority that the strict reading accepts is read alike by the
          compatibility reading, so it is not parsed again in the strict reading); an authority that gives the same is
          the authority of the URL, and the URL is read (ex: "my_app://u:p@h:8080/a@b"); or
        - ends with ':' (an empty port) and is such an authority without it in the strict reading; or
        - is no authority in the compatibility reading, has no '@', and names another host than that reading: it
          starts with '[' and is followed by a '/', a '?' or a '#' (the host is the text in the brackets), or it is a
          host and a port of digits only, followed by an '@'; or
        - has an '@' with text after it, the URL has an '@' after the text authority (after a '/', a '?' or a '#'
          alike), and the compatibility reading has another host than that text, or a port; or
        - the compatibility reading takes a text with an '@' for the scheme (the text before the first "://"): such a
          text is no scheme (see getTextAuthority()), and the server of that reading is the one after the later "://"
          (ex: "u\\:p@a.example/p?next=http://b.example/", read with the host "b.example"), whatever makes the text
          before the path no authority

        The parts are compared as they are written (not percent-decoded): both readings take them from the text
    */
    static bool compatRefusesTextAuthority(const char* url, int options) {
        options &= ~(QURL_DECODE | QURL_DECODE_PATH | QURL_KEEP_BRACKETS | QURL_MODE_MASK);
        qore_url_private compat;
        compat.check_socket_host = false;
        if (compat.parseMode(url, options, false, nullptr) || !compat.host || !compat.host->size()) {
            return false;
        }
        // a text with an '@' taken for the scheme: the user information and the host before the path are in it
        if (compat.protocol && strchr(compat.protocol->c_str(), '@')) {
            return true;
        }
        std::string str(url);
        std::string prefix, authority, rest;
        getTextAuthority(str, prefix, authority, rest);
        int text_authority = authorityDiffers(prefix, authority, compat, options);
        // 1: another server, 0: the same server, which is the authority of the URL, -1: no authority with a host, for
        // which the rules below apply
        if (text_authority >= 0) {
            return text_authority > 0;
        }
        // an empty port counts as a valid one
        if (!authority.empty() && authority.back() == ':') {
            qore_url_private text;
            text.check_socket_host = false;
            if (!text.parseMode(("http://" + authority.substr(0, authority.size() - 1) + "/").c_str(), options, true,
                    nullptr) && text.host && text.host->size()) {
                return true;
            }
        }
        // a text that is no authority in the reading, but names a host: a host in brackets that is not valid there
        // (ex: "[a.example]", "[::1]x", "[fe80::1%]"), or a host with a port that is not valid (ex:
        // "a.example:99999"); the reading of the URL must have the same host
        if (text_authority < 0 && !authority.empty() && authority.find('@') == std::string::npos) {
            if (authority[0] == '[') {
                // the text in the brackets, or after the '[' if there is no ']'
                size_t close = authority.find(']');
                if (!rest.empty() && otherHost(compat, authority.substr(1, close == std::string::npos
                        ? std::string::npos : close - 1))) {
                    return true;
                }
            } else {
                size_t colon = authority.find(':');
                if (colon && colon != std::string::npos && colon + 1 < authority.size()
                        && authority.find_first_not_of("0123456789", colon + 1) == std::string::npos
                        && rest.find('@') != std::string::npos && otherHost(compat, authority.substr(0, colon))) {
                    return true;
                }
            }
        }
        // user information that ends in the text authority, whatever the host and the port after it
        size_t at = authority.rfind('@');
        // (the URL has an '@' after the text authority, in its path, its query or its fragment)
        if (at != std::string::npos && at + 1 < authority.size() && rest.find('@') != std::string::npos) {
            std::string after = authority.substr(at + 1);
            if (compat.port || otherHost(compat, after)) {
                return true;
            }
        }
        return false;
    }

private:
    //! reports the URL that this object read with the compatibility reading if the strict reading refuses it (the URL
    //! parse mode Warn; qore#8827)
    DLLLOCAL void warnStrictReading(const char* url, int options) const {
        qore_url_private strict_url;
        // the exception of the strict reading only gives the description of the warning: it is not the caller's,
        // as the result is the compatibility reading, so it is cleared below on every path
        ExceptionSink strict_sink;
        int strict_rc = strict_url.parseMode(url, options, true, &strict_sink);
        const char* err;
        std::string desc;
        // a strict reading that raises an exception (ex: for a part whose percent-decoding fails) refuses the URL,
        // also if parts are left
        if (strict_rc) {
            err = "URL-STRICT-REFUSED";
            // the message of the strict reading gives no text of the URL
            if (strict_sink) {
                QoreStringValueHelper str(strict_sink.getExceptionDesc());
                desc = str->c_str();
            } else {
                desc = "URL cannot be parsed";
            }
        } else {
            // a URL that the strict reading accepts is read as it reads it, so it is never reported (qore#9640):
            // parse() calls this only for a URL that the strict reading refuses
            strict_sink.clear();
            return;
        }
        strict_sink.clear();
        q_url_report_parse_warning(err, desc, getWarningOrigin(strict_url, url), url);
    }

    //! returns the origin of the URL as read by this object for a warning: the scheme, the host and the port, without
    //! user information, path, query or fragment (see q_url_warning_origin())
    DLLLOCAL std::string getWarningOrigin(const qore_url_private& strict_url, const char* url) const {
        std::vector<std::string> passwords;
        for (const QoreStringNode* pw : {password, strict_url.password}) {
            if (pw && !pw->empty()) {
                passwords.emplace_back(pw->c_str(), pw->size());
            }
        }
        // the host with its length: a NUL character in it does not cut it (a "socket=" host is decoded)
        return q_url_warning_origin(url, protocol ? protocol->c_str() : nullptr,
            host ? std::string(host->c_str(), host->size()) : std::string(), port_given ? port : -1, passwords);
    }
};

std::string q_mask_url_password(const char* url) {
    return q_mask_url_password(std::string(url ? url : ""));
}

const char q_url_invalid_host_zone_text[] = "host has an IPv6 address with an invalid zone; a zone must not be empty "
    "and must have only unreserved characters (letters, digits, '-', '.', '_' and '~')";

const char q_url_invalid_zone_text[] = "URL has an IPv6 address with an invalid zone; a zone must not be empty and "
    "must have only unreserved characters (letters, digits, '-', '.', '_' and '~'), which can be percent-encoded after "
    "the RFC 6874 delimiter \"%25\" (ex: \"http://[fe80::1%25eth0]\" or \"http://[fe80::1%eth0]\")";

const char q_url_invalid_socket_host_text[] = "has an invalid host for a UNIX domain socket; the host must be the "
    "absolute path of the socket, without control characters and without a port";

const char q_url_invalid_scheme_text[] = "the text before \"://\" is not a valid URL scheme; a scheme is a letter "
    "followed by letters, digits, '+', '-' or '.' (RFC 3986 section 3.1)";

size_t q_url_scheme_end(const std::string& str) {
    // the text before a "://" is a scheme only if it is a valid scheme (RFC 3986 section 3.1), with the check of
    // QoreUriReference and get_masked_url_scheme(): a "://" after the password of a URL without a scheme would
    // otherwise leave the password before the text that is masked (qore#8827), and be given as the scheme
    // (qore#8959)
    size_t start = str.find("://");
    if (start == std::string::npos || !QoreUriReference::isValidScheme(str.data(), start)) {
        return 0;
    }
    return start + 3;
}

bool q_url_has_invalid_scheme(const std::string& url) {
    size_t start = url.find("://");
    if (start == std::string::npos) {
        return false;
    }
    // the fragment is all from the first '#' (RFC 3986 section 3.5), and the parser sets it aside before it looks for
    // the scheme: a "://" in it is not a scheme separator
    size_t hash = url.find('#');
    if (hash != std::string::npos && hash < start) {
        return false;
    }
    return !q_url_scheme_end(url);
}

bool q_url_misreads_scheme(const std::string& url) {
    return !q_url_scheme_end(url) && url.find("://") != std::string::npos;
}

// returns the offset of the first ':' after the scheme that can start a password, or std::string::npos: a ':' of an
// IPv6 address in brackets at the start of the authority cannot (RFC 3986 user information has no '[' or ']'); the
// brackets are skipped only if they close such a host: the ']' comes before any '/', '?', '#' or '@' (a ']' after them
// would hide the ':' of a password in user information that starts with a '[' and ends with a ']'), the text in them
// is an IPv6 address, the ']' is followed by the end of the host (a ':' and a port, '/', '?', '#', ',' or the end),
// and no '@' follows it anywhere; otherwise the text in the brackets is the start of user information, as release
// 2.2.1 read it when an '@' is still to come, also after a '/', '?' or '#' (it carried the user information on to a
// later '@' through a path or a query, and did not end it at a '#'), and the password can start in it (also one that
// has the form of an IPv6 address, with or without a zone)
static size_t q_url_first_colon(const std::string& str, size_t start) {
    if (start < str.size() && str[start] == '[') {
        size_t right_bracket = str.find(']', start);
        size_t end = str.find_first_of("/?#@", start);
        if (right_bracket != std::string::npos && (end == std::string::npos || right_bracket < end)) {
            size_t next = right_bracket + 1;
            if ((next == str.size() || memchr(":/?#,", str[next], 5))
                    && str.find('@', next) == std::string::npos
                    && q_url_is_ip_literal(str.c_str() + start + 1, right_bracket - start - 1)) {
                start = next;
            }
        }
    }
    return str.find(':', start);
}

// finds the user information that release 2.2.1 read in a URL (qore#8827): returns false if it read none, and
// otherwise gives the offset of the '@' that ends it, and the offset and the length of the password, with pw_len set
// to std::string::npos if it read no password
static bool q_url_legacy_userinfo(const std::string& url, size_t& at, size_t& pw_pos, size_t& pw_len) {
    // the steps of the parser of release 2.2.1 up to the password, on the URL as given: the scheme ends at the
    // first "://", the path at the first '/' (or else '?') after any user information, and a '#' ends nothing
    size_t base = 0;
    bool file_or_none = true;
    size_t protocol_separator = url.find("://");
    if (protocol_separator != std::string::npos) {
        base = protocol_separator + 3;
        std::string protocol = url.substr(0, protocol_separator);
        for (char& c : protocol) {
            c = qore_ascii_tolower(c);
        }
        file_or_none = protocol == "file";
        // a Windows path in a file:// URL ("file:///c:/dir")
        if (file_or_none) {
            std::string rest = url.substr(base);
            if (rest.size() >= 3 && (rest[0] == '/' || rest[0] == '\\')
                    && qore_isalpha(rest[1]) && rest[2] == ':'
                    && !qore_isdigit(rest[3]) && rest.find('@') == std::string::npos) {
                return false;
            }
        }
    }
    std::string sbuf = url.substr(base);
    // a Windows or UNC path without a scheme or in a file:// URL
    if (file_or_none && sbuf.size() >= 2
            && ((qore_isalpha(sbuf[0]) && sbuf[1] == ':'
                    && !qore_isdigit(sbuf[2]))
                || (sbuf[0] == '\\' && sbuf[1] == '\\')
                || (sbuf[0] == '/' && sbuf[1] == '/'))
            && sbuf.find('@') == std::string::npos) {
        return false;
    }

    // the end of the user information: after the first '@' that follows the first ':', unless the text after that
    // ':' has a port (1 to 5 digits before a '/' or the end)
    size_t path_start = sbuf.find(':');
    if (path_start != std::string::npos && path_start) {
        if (!q_url_has_port_text(sbuf.c_str() + path_start + 1)) {
            path_start = sbuf.find('@', path_start + 1);
        } else if (sbuf.find('@', path_start + 1) == std::string::npos) {
            path_start = std::string::npos;
        }
    }
    if (path_start == std::string::npos) {
        path_start = 0;
    }

    // the path starts at the first '/', or else the first '?', after that; the user information then ends at the
    // last '@' before the path, unless a ':' and an '@' follow the '/' or '?' (issue #3457)
    path_start = sbuf.find('/', path_start);
    if (path_start == std::string::npos) {
        path_start = sbuf.find('?');
    }
    if (path_start != std::string::npos) {
        size_t char_pos = sbuf.find(':', path_start + 1);
        if (char_pos != std::string::npos) {
            size_t char_pos2 = sbuf.find('@', path_start + 1);
            if (char_pos2 != std::string::npos) {
                if (char_pos2 > char_pos) {
                    char_pos = char_pos2;
                }
                path_start = sbuf.find('/', char_pos + 1);
                if (path_start == std::string::npos) {
                    path_start = sbuf.find('?', char_pos + 1);
                }
            }
        }
        if (path_start != std::string::npos) {
            sbuf.erase(path_start);
        }
    }

    // the user information ends at the last '@' before the path, and the password is from the first ':' to it
    size_t username_end = sbuf.rfind('@');
    if (username_end == std::string::npos) {
        return false;
    }
    at = base + username_end;
    size_t pw_start = sbuf.find(':');
    if (pw_start == std::string::npos || pw_start > username_end) {
        pw_len = std::string::npos;
        return true;
    }
    pw_pos = base + pw_start + 1;
    pw_len = username_end - (pw_start + 1);
    return true;
}

// the text of the error for an ambiguous authority: it gives no text of the URL, which can hold a password (qore#8827)
const char q_url_ambiguous_authority_text[] = "has an ambiguous authority: it ends at a raw '#', '?' or '/' before an "
    "'@' that can end user information; a '#', '?' or '/' in a user name or a password must be given as \"%23\", "
    "\"%3F\" or \"%2F\", and an '@' in a path, a query or a fragment as \"%40\"";

bool q_url_has_invalid_authority_char(const char* str, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if (c == '\\' || c < 0x20 || c == 0x7f) {
            return true;
        }
    }
    return false;
}

// returns true if a percent-decoded host contains a WHATWG-forbidden host code point
// (C0/DEL, space, '\', '@', ':', '/', '?', '#', '[', ']', '%', '<', '>', '^', '|'); keeps ',' for host lists
// (qore#9545)
static bool q_url_has_invalid_decoded_host_char(const char* str, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);
        if (c <= 0x20 || c == 0x7f) {
            return true;
        }
        switch (c) {
            case '\\':
            case '@':
            case ':':
            case '/':
            case '?':
            case '#':
            case '[':
            case ']':
            case '%':
            case '<':
            case '>':
            case '^':
            case '|':
                return true;
            default:
                break;
        }
    }
    return false;
}

// fixed error text for raw '\' or control characters in authority components; gives no text of the URL (qore#9545)
const char q_url_invalid_userinfo_text[] = "has an invalid character in user information: '\\' and control characters "
    "must be percent-encoded (ex: \"%5C\")";

const char q_url_invalid_host_text[] = "has an invalid character in the host: '\\' and control characters are not "
    "allowed";

// returns true if the text is an IPv6 address in brackets, with an optional zone and an optional port from 1 to 65535
static bool q_url_is_bracketed_ip_literal_authority(const std::string& text) {
    if (text.size() < 3 || text[0] != '[') {
        return false;
    }
    size_t close = text.find(']');
    if (close == std::string::npos || !q_url_is_ip_literal(text.c_str() + 1, close - 1)) {
        return false;
    }
    if (close + 1 == text.size()) {
        return true;
    }
    size_t digits = text.size() - close - 2;
    if (text[close + 1] != ':' || !digits || digits > 5
            || text.find_first_not_of("0123456789", close + 2) != std::string::npos) {
        return false;
    }
    int port = 0;
    for (size_t i = close + 2; i < text.size(); ++i) {
        port = port * 10 + (text[i] - '0');
    }
    return port > 0 && port <= 65535;
}

bool q_url_authority_is_ambiguous(const std::string& url, size_t authority_end) {
    // an authority that is an IPv6 address in brackets, with an optional port, and no '@' gives no user information
    // that release 2.2.1 could have read in it: the ':' in the brackets does not start a password (ex:
    // "http://[::1]/@scope/pkg", which has the host "::1" and the path "/@scope/pkg")
    size_t sep = url.find("://");
    size_t start = sep != std::string::npos && sep + 3 <= authority_end ? sep + 3 : 0;
    if (authority_end <= url.size() && start < authority_end) {
        std::string text = url.substr(start, authority_end - start);
        if (text.find('@') == std::string::npos && q_url_is_bracketed_ip_literal_authority(text)) {
            return false;
        }
    }
    size_t at, pw_pos, pw_len;
    return q_url_legacy_userinfo(url, at, pw_pos, pw_len) && at >= authority_end;
}

void q_raise_url_refused(ExceptionSink* xsink, const char* err, const char* prefix, ExceptionSink& parse_sink) {
    if (parse_sink) {
        {
            // the helper can refer to the description in the exception, so the exception is cleared after it
            QoreStringValueHelper desc(parse_sink.getExceptionDesc());
            xsink->raiseException(err, "%s%s", prefix, desc->c_str());
        }
        parse_sink.clear();
        return;
    }
    xsink->raiseException(err, "%sURL cannot be parsed", prefix);
}

bool q_url_parser_reads_user_info(const std::string& url) {
    qore_url_private url_priv;
    url_priv.parseMode(url.c_str(), 0, true, nullptr);
    // the user information is checked also when the URL cannot be parsed: a host or a port that parse_url() refuses
    // after the user information is read leaves it set, and the proxy URL parser could otherwise take the user name
    // and the password for the host and the port
    return (url_priv.username && !url_priv.username->empty())
        || (url_priv.password && !url_priv.password->empty());
}

// finds the password that release 2.2.1 read in a URL (qore#8827); returns false if it read none
static bool q_url_legacy_password_span(const std::string& url, size_t& pos, size_t& len) {
    size_t at;
    return q_url_legacy_userinfo(url, at, pos, len) && len != std::string::npos;
}

// finds the password that the parser finds in a URL without a NUL character; returns -1 if the URL cannot be parsed,
// 1 if the password is not found in the URL as given, and 0 otherwise (len is 0 if it has no password or an empty one)
static int q_url_parser_password_span(const std::string& str, size_t& pos, size_t& len) {
    len = 0;
    qore_url_private url_priv;
    url_priv.parseMode(str.c_str(), 0, true, nullptr);
    if (!url_priv.isValid()) {
        return -1;
    }
    if (url_priv.password && !url_priv.password->empty()) {
        // the password follows the first ':' after the scheme and is followed by an '@'
        std::string needle = std::string(":") + url_priv.password->c_str() + "@";
        size_t found = str.find(needle, q_url_scheme_end(str));
        if (found == std::string::npos) {
            return 1;
        }
        pos = found + 1;
        len = url_priv.password->size();
    }
    return 0;
}

bool q_url_may_hide_password(const std::string& url, size_t& colon) {
    size_t start = q_url_scheme_end(url);
    size_t at = url.rfind('@');
    if (at == std::string::npos || at < start) {
        return false;
    }
    colon = url.find(':', start);
    if (colon == std::string::npos || colon > at) {
        return false;
    }
    qore_url_private url_priv;
    url_priv.parseMode(url.c_str(), 0, true, nullptr);
    if (!url_priv.isValid()) {
        // a URL that cannot be parsed is masked as such by the caller
        return false;
    }

    // the ':' characters that the parser's own reading accounts for: the one before the password that it finds and
    // any in that password, any in an IPv6 address in brackets, and the one before the port
    size_t pw_begin = std::string::npos;
    size_t pw_end = std::string::npos;
    // the offset of the host, if it is known
    size_t host_start = std::string::npos;
    size_t authority = start;
    if (!start && url.compare(0, 2, "//") == 0) {
        authority = 2;
    }
    if (url_priv.password && !url_priv.password->empty()) {
        size_t pos, len;
        if (q_url_parser_password_span(url, pos, len) || !len) {
            // the password is not found as given: no ':' is accounted for
            return true;
        }
        pw_begin = pos - 1;
        pw_end = pos + len;
        host_start = pw_end + 1;
    } else if (url_priv.username) {
        // a user name and an empty password or none
        std::string user_info = std::string(url_priv.username->c_str()) + (url_priv.password ? ":" : "") + "@";
        if (url.compare(authority, user_info.size(), user_info) == 0) {
            if (url_priv.password) {
                pw_begin = authority + url_priv.username->size();
                pw_end = pw_begin + 1;
            }
            host_start = authority + user_info.size();
        }
    } else {
        // a ':' that release 2.2.1 read as the start of a password is not accounted for as a port
        size_t legacy_pw_pos, legacy_pw_len;
        if (!q_url_legacy_password_span(url, legacy_pw_pos, legacy_pw_len) || !legacy_pw_len) {
            host_start = authority;
        }
    }
    size_t bracket_end = std::string::npos;
    size_t port_colon = std::string::npos;
    if (host_start != std::string::npos && url_priv.host && host_start < url.size()) {
        size_t host_end;
        if (url[host_start] == '[') {
            bracket_end = url.find(']', host_start);
            host_end = bracket_end == std::string::npos ? std::string::npos : bracket_end + 1;
        } else {
            host_end = url.find_first_of(":/?#", host_start);
        }
        // a port: digits up to the end of the authority
        if (host_end != std::string::npos && host_end < url.size() && url[host_end] == ':') {
            size_t port_end = url.find_first_of("/?#", host_end + 1);
            if (port_end == std::string::npos) {
                port_end = url.size();
            }
            bool digits = true;
            for (size_t i = host_end + 1; i < port_end; ++i) {
                if (url[i] < '0' || url[i] > '9') {
                    digits = false;
                    break;
                }
            }
            if (digits) {
                port_colon = host_end;
            }
        }
    }

    // any other ':' before the last '@' can start a password that the parser does not find
    for (; colon != std::string::npos && colon < at; colon = url.find(':', colon + 1)) {
        if (pw_begin != std::string::npos && colon >= pw_begin && colon < pw_end) {
            continue;
        }
        if (bracket_end != std::string::npos && colon > host_start && colon < bracket_end) {
            continue;
        }
        if (colon == port_colon) {
            continue;
        }
        return true;
    }
    return false;
}

bool q_url_legacy_password_differs(const std::string& url) {
    size_t legacy_pos, legacy_len;
    if (url.find('\0') != std::string::npos || !q_url_legacy_password_span(url, legacy_pos, legacy_len)
            || !legacy_len) {
        return false;
    }
    size_t pos, len;
    if (q_url_parser_password_span(url, pos, len)) {
        return true;
    }
    return len != legacy_len || pos != legacy_pos;
}

bool q_url_compat_refuses_text_authority(const std::string& url) {
    if (url.find('\0') != std::string::npos) {
        return false;
    }
    qore_url_private strict;
    return strict.parseMode(url.c_str(), 0, true, nullptr)
        && qore_url_private::compatRefusesTextAuthority(url.c_str(), 0);
}

bool q_url_compat_host_masked(const std::string& url, int options) {
    options &= ~QURL_MODE_MASK;
    // the compatibility reading, in every URL parse mode: a URL is masked where it is displayed, whose mode can differ
    // from the mode of the code that reads it, and the compatibility reading is the reading that can take text of the
    // user information for the host; an explicit mode is read without a warning and without the check of a
    // restricting sandbox, which only applies to the mode in effect
    // the masking takes the compatibility reading of Qore 2 itself, without the rule that reads a URL whose text
    // authority it reads otherwise with the strict reading or refuses it (qore#9640): a password that this reading
    // takes for part of the host is masked also where the URL is refused, also for its "socket=" host
    qore_url_private compat;
    compat.check_socket_host = false;
    const QoreString* host = (url.find('\0') == std::string::npos
        && !compat.parseMode(url.c_str(), options, false, nullptr)) ? compat.host : nullptr;
    if (!host || !qore_msg_host_masked(*host)) {
        return false;
    }
    // a host that the strict reading gives too was not taken from the user information (ex: a "socket=" host that
    // starts with '[')
    QoreURL strict(url, options | QURL_MODE_STRICT);
    const QoreString* strict_host = strict.isValid() ? strict.getHost() : nullptr;
    return !strict_host || !strict_host->equal(*host);
}

std::string q_url_message_text(const std::string& url) {
    // an empty string has nothing to mask
    if (url.empty()) {
        return url;
    }
    // a URL with a NUL character is refused by the parser too
    if (url.find('\0') != std::string::npos) {
        return "<masked>";
    }
    QoreURL u(url.c_str(), QURL_MODE_STRICT);
    // a URL whose host can hold credentials in the compatibility reading is not given in any form (qore#9640): the
    // password that such a host holds is not one that the readings find, so it cannot be masked in place
    if (!u.isValid() || q_url_compat_host_masked(url, QURL_KEEP_BRACKETS)) {
        return "<masked>";
    }
    return q_mask_url_password(url);
}

bool q_url_masked_text_hides_more(const std::string& url, const QoreString* password, std::string& masked) {
    masked = q_url_message_text(url);
    if (masked == url) {
        return false;
    }
    size_t prefix = 0;
    while (prefix < masked.size() && prefix < url.size() && masked[prefix] == url[prefix]) {
        ++prefix;
    }
    size_t suffix = 0;
    while (suffix < masked.size() - prefix && suffix < url.size() - prefix
            && masked[masked.size() - 1 - suffix] == url[url.size() - 1 - suffix]) {
        ++suffix;
    }
    size_t hidden_len = url.size() - prefix - suffix;
    // the masking hides exactly the password that the reader found, which its own URL masks too
    return !password || !hidden_len || hidden_len != password->size()
        || memcmp(url.data() + prefix, password->c_str(), hidden_len);
}

bool q_url_utf8_text(const QoreString& url, std::string& utf8, bool& converted) {
    const QoreEncoding* enc = url.getEncoding();
    // the bytes are the text of the URL only when every ASCII character is the same byte as in UTF-8 and no byte of
    // another character is an ASCII byte: in UTF-8, and in such an encoding in text with ASCII characters only (in
    // EBCDIC, UTF-16 or UTF-7 the delimiters of a URL are other bytes, so that a password in it would not be found;
    // a trail byte of Shift_JIS can be an ASCII delimiter) (qore#9022)
    if (enc == QCS_UTF8 || (qore_encoding_private::get(*enc)->isAsciiIdentical() && url.isDataAscii())) {
        utf8.assign(url.c_str(), url.size());
        converted = false;
        return true;
    }
    ExceptionSink xsink;
    TempEncodingHelper tmp(url, QCS_UTF8, &xsink);
    if (xsink) {
        // a string that is not valid in its encoding has no text that can be read as a URL
        xsink.clear();
        return false;
    }
    utf8.assign(tmp->c_str(), tmp->size());
    converted = true;
    return true;
}

bool q_url_wire_text(const QoreString& url, std::string& text, bool& converted, ExceptionSink* xsink) {
    const QoreEncoding* enc = url.getEncoding();
    if (enc == QCS_UTF8 || qore_encoding_private::get(*enc)->isAsciiIdentical()) {
        converted = false;
        return true;
    }
    ExceptionSink conv_xsink;
    TempEncodingHelper tmp(url, QCS_UTF8, &conv_xsink);
    if (conv_xsink) {
        // an exception that is not a conversion error (ex: the cancellation of the thread) is raised as it is
        QoreStringDataHelper conv_err(conv_xsink.getExceptionErr());
        if (!conv_err || strcmp(conv_err.c_str(), "ENCODING-CONVERSION-ERROR")) {
            xsink->assimilate(conv_xsink);
            return false;
        }
        // a string that is not valid in its encoding has no text that can be read as a URL; the error is not given,
        // as it can show the string
        conv_xsink.clear();
        return false;
    }
    text.assign(tmp->c_str(), tmp->size());
    converted = true;
    return true;
}

QoreStringNode* q_url_text_to_encoding(const std::string& utf8, const QoreEncoding* enc) {
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(utf8, QCS_UTF8));
    if (enc == QCS_UTF8) {
        return str.release();
    }
    ExceptionSink xsink;
    QoreStringNode* rv = str->convertEncoding(enc, &xsink);
    if (!rv) {
        // the text came from a string in the encoding with ASCII characters added, so this is not expected; the
        // result is not given in another form
        xsink.clear();
        return new QoreStringNode("<masked>", QCS_UTF8);
    }
    return rv;
}

QoreStringNode* q_get_masked_url(const QoreStringNode* url) {
    std::string utf8;
    bool converted;
    if (!q_url_utf8_text(*url, utf8, converted)) {
        return q_url_text_to_encoding("<masked>", url->getEncoding());
    }
    std::string rv = q_url_message_text(utf8);
    if (!converted) {
        return new QoreStringNode(rv, url->getEncoding());
    }
    // a string that was converted is returned as given when nothing is masked, otherwise the result is given in its
    // encoding
    if (rv == utf8) {
        url->ref();
        return const_cast<QoreStringNode*>(url);
    }
    return q_url_text_to_encoding(rv, url->getEncoding());
}

std::string q_mask_url_password(const std::string& url) {
    std::string str(url);
    // the text from begin to end is masked: it covers each password found below, so that, when they differ, the text
    // between them is masked too
    size_t begin = std::string::npos;
    size_t end = 0;
    auto add = [&begin, &end] (size_t pos, size_t len) {
        if (pos < begin) {
            begin = pos;
        }
        if (pos + len > end) {
            end = pos + len;
        }
    };

    // the password that release 2.2.1 read in the URL as given is masked: a raw '#' ends the authority, so that a
    // password with a raw '#' is not found by the parser (such a URL either cannot be parsed now or has an empty
    // authority), but release 2.2.1 read it, and a URL with a raw '#' in its password can come from code written for
    // it (qore#8827); release 2.2.1 read only the part before any NUL character
    size_t nul = str.find('\0');
    size_t pos, len;
    if (q_url_legacy_password_span(nul == std::string::npos ? str : str.substr(0, nul), pos, len) && len) {
        add(pos, len);
    }
    // a string with a NUL character cannot be parsed, as the parser would only see the part before the NUL
    // character, so it is masked as a URL that cannot be parsed, below
    bool valid = false;
    if (nul == std::string::npos) {
        // and the password that the parser finds, where it appears
        if (!q_url_parser_password_span(str, pos, len)) {
            valid = true;
            if (len) {
                add(pos, len);
            }
        }
    }

    // release 2.2.1 took all text before the first "://" for the scheme, also text that is not a scheme (RFC 3986
    // section 3.1), such as the user information and the host of a URL without a scheme that has a "://" later in its
    // path, query or fragment, and found no password in it; the parser refuses such a URL unless the "://" is in the
    // fragment (qore#8959), so such a URL is masked as one that cannot be parsed (qore#8827)
    if (valid && q_url_misreads_scheme(str)) {
        valid = false;
    }

    // a URL with a ':' before its last '@' that the parser's own reading does not account for (as the start of the
    // password that it finds, in it, in an IPv6 address in brackets or before the port): the text after it can be a
    // password that neither the parser nor release 2.2.1 reads as such (after a raw '#', '?', '/' or '@' in the user
    // name, or a second user name and password), so it is masked as a URL that cannot be parsed, from that ':' to the
    // last '@' (qore#8827)
    size_t hidden;
    if (valid && q_url_may_hide_password(str, hidden)) {
        valid = false;
        add(hidden + 1, str.rfind('@') - hidden - 1);
    }

    // a URL that cannot be parsed (or whose password is not found as given): any text between the first ':' and the
    // last '@' is taken for a password, as it can have a raw '?', '#' or '/' (a raw '#' ends the authority, so that
    // the "port" is the start of the password, and the URL cannot be parsed), so the text is masked also when one of
    // them comes before the '@' (qore#8827)
    if (!valid) {
        size_t start = q_url_scheme_end(str);
        size_t at = str.rfind('@');
        if (at != std::string::npos && at >= start) {
            size_t colon = q_url_first_colon(str, start);
            if (colon != std::string::npos && colon < at) {
                add(colon + 1, at - colon - 1);
            }
        }
    }

    if (begin != std::string::npos) {
        str.replace(begin, end - begin, "<masked>");
    }
    return str;
}

std::string q_url_warning_text(const std::string& text) {
    // the most bytes given; the text is cut before a character that would make it longer, and "..." is appended
    static constexpr size_t max_bytes = 256;
    std::string rv;
    const char* p = text.data();
    size_t len = text.size();
    size_t i = 0;
    while (i < len) {
        unsigned char c = static_cast<unsigned char>(p[i]);
        char buf[8];
        const char* add = p + i;
        size_t add_len = 1;
        size_t step = 1;
        if (c == '\\') {
            // a '\' is doubled, so that an escape in the text cannot be taken for one that is made here
            add = "\\\\";
            add_len = 2;
        } else if (c < 0x20 || c == 0x7f) {
            snprintf(buf, sizeof(buf), "\\x%02x", c);
            add = buf;
            add_len = 4;
        } else if (c >= 0x80) {
            qore_offset_t clen = QCS_UTF8->getCharLen(p + i, len - i);
            if (clen <= 0 || static_cast<size_t>(clen) > len - i) {
                // a byte that is not valid UTF-8
                snprintf(buf, sizeof(buf), "\\x%02x", c);
                add = buf;
                add_len = 4;
            } else {
                step = static_cast<size_t>(clen);
                unsigned cp = 0;
                if (step == 2) {
                    cp = ((c & 0x1f) << 6) | (static_cast<unsigned char>(p[i + 1]) & 0x3f);
                } else if (step == 3) {
                    cp = ((c & 0x0f) << 12) | ((static_cast<unsigned char>(p[i + 1]) & 0x3f) << 6)
                        | (static_cast<unsigned char>(p[i + 2]) & 0x3f);
                }
                // the C1 control characters (ex: NEL) and the line and paragraph separators end a line in some
                // readers
                if ((cp >= 0x80 && cp < 0xa0) || cp == 0x2028 || cp == 0x2029) {
                    snprintf(buf, sizeof(buf), "\\u%04x", cp);
                    add = buf;
                    add_len = 6;
                } else {
                    add_len = step;
                }
            }
        }
        if (rv.size() + add_len > max_bytes) {
            rv += "...";
            break;
        }
        rv.append(add, add_len);
        i += step;
    }
    return rv;
}

//! returns true if \a text contains \a part, in time linear in the sizes of both (the Knuth-Morris-Pratt algorithm)
/** std::string::find() can take time quadratic in them (ex: a part "aa...ab" in a text "aa...a"), and the texts
    searched by q_url_warning_origin() are parts of a URL of any length (the independent review of the qore#8827
    fix-up, N4)
*/
static bool q_url_contains(const std::string& text, const std::string& part) {
    if (part.empty()) {
        return true;
    }
    if (part.size() > text.size()) {
        return false;
    }
    // fail[i]: the length of the longest proper prefix of part[0..i] that is also a suffix of it
    std::vector<size_t> fail(part.size(), 0);
    for (size_t i = 1, k = 0; i < part.size(); ++i) {
        while (k && part[i] != part[k]) {
            k = fail[k - 1];
        }
        if (part[i] == part[k]) {
            ++k;
        }
        fail[i] = k;
    }
    for (size_t i = 0, k = 0; i < text.size(); ++i) {
        while (k && text[i] != part[k]) {
            k = fail[k - 1];
        }
        if (text[i] == part[k] && ++k == part.size()) {
            return true;
        }
    }
    return false;
}

std::string q_url_warning_origin(const std::string& url, const char* scheme, const std::string& host, int port,
        const std::vector<std::string>& passwords) {
    // the text that q_mask_url_password() hides in the URL: every password that either reading finds, and, in a URL
    // that the strict reading cannot parse, all from the first ':' to the last '@'
    std::string masked = q_mask_url_password(url);
    std::string hidden;
    if (masked != url) {
        size_t prefix = 0;
        while (prefix < masked.size() && prefix < url.size() && masked[prefix] == url[prefix]) {
            ++prefix;
        }
        size_t suffix = 0;
        while (suffix < masked.size() - prefix && suffix < url.size() - prefix
                && masked[masked.size() - 1 - suffix] == url[url.size() - 1 - suffix]) {
            ++suffix;
        }
        hidden = url.substr(prefix, url.size() - prefix - suffix);
    }
    // a part that the masking hides, or that holds a password, is given as "<masked>"; each search takes linear time
    auto hides = [&hidden, &passwords] (const std::string& part) -> bool {
        if (part.empty()) {
            return false;
        }
        if (!hidden.empty() && q_url_contains(hidden, part)) {
            return true;
        }
        for (const std::string& pw : passwords) {
            if (!pw.empty() && (q_url_contains(part, pw) || q_url_contains(pw, part))) {
                return true;
            }
        }
        return false;
    };
    // the compatibility reading takes a '#' or a '?' and the text after it (a fragment or a query, which can hold a
    // token) for part of the host: only the text before it is given, and no port, which then comes from that text
    std::string host_part = host;
    size_t host_end = host.find_first_of("#?");
    if (host_end != std::string::npos) {
        host_part.erase(host_end);
        port = -1;
    }
    std::string rv;
    if (scheme && *scheme) {
        // a protocol that is not a scheme can hold the user information (qore#8912, qore#8959)
        rv = QoreUriReference::isValidScheme(scheme, strlen(scheme)) ? scheme : "<masked>";
        rv += "://";
    }
    if (!host_part.empty()) {
        // a host that can hold user information (ex: "user:password", which the compatibility reading takes from
        // "http://user:password:3128") is masked as in the messages of connections (qore_msg_host_masked())
        if (hides(host_part) || qore_msg_host_masked(host_part)) {
            rv += "<masked>";
        } else if (host_part.find(':') != std::string::npos && host_part[0] != '[') {
            // an IPv6 address, given in brackets
            rv += '[';
            rv += host_part;
            rv += ']';
        } else {
            rv += host_part;
        }
    }
    if (port >= 0) {
        std::string port_str = std::to_string(port);
        rv += ':';
        rv += hides(port_str) ? std::string("<masked>") : port_str;
    }
    // the whole origin is escaped and capped once, so that no part of it can skip it: the compatibility reading takes
    // any character for the host (ex: a newline, which would start a line of its own on the standard error output),
    // also in the zone of an IPv6 address, after its '%'
    return rv.empty() ? std::string("<masked>") : q_url_warning_text(rv);
}

// returns true if the host, as the parser gives it, is an IPv6 address that can be followed by '%' and a zone: the
// parser gives a zone that it decoded after the RFC 6874 delimiter "%25" after a single '%' (ex: the host "fe80::1%25"
// of "http://[fe80::1%2525]/", whose zone is "25"), which q_url_is_ip_literal() reads as the delimiter "%25" and an
// empty zone; the zone is read verbatim then, with the rule of every zone (q_url_zone_is_valid()), which no ':' or '@'
// passes (qore#9640)
static bool q_msg_host_is_ip_literal(const char* host, size_t len) {
    if (q_url_is_ip_literal(host, len)) {
        return true;
    }
    const char* pct = static_cast<const char*>(memchr(host, '%', len));
    if (!pct) {
        return false;
    }
    size_t addr_len = static_cast<size_t>(pct - host);
    // inet_pton() reads the address as a C string, which a NUL character would cut
    if (memchr(host, '\0', addr_len)) {
        return false;
    }
    std::string addr(host, addr_len);
    struct in6_addr in6;
    if (inet_pton(AF_INET6, addr.c_str(), &in6) != 1) {
        return false;
    }
    return q_url_zone_is_valid(pct + 1, len - addr_len - 1);
}

bool qore_msg_host_masked(const char* host, size_t len) {
    if (!host || !len) {
        return false;
    }
    // a NUL character: the text after it would be cut from a message, which shows a C string, and from any check of
    // the host as one; the host is masked, as get_masked_host() masks it, also a UNIX socket path that holds one
    if (memchr(host, '\0', len)) {
        return true;
    }
    if (memchr(host, '@', len)) {
        return true;
    }
    // a UNIX socket path is not masked, unless it has a ':': the compatibility reading takes a host that starts with
    // a '/' from text such as "http:///user:password:80/p@x", where the text up to the port holds user information;
    // the socket is still used, and only the message is masked (qore#9640)
    if (host[0] == '/') {
        return memchr(host, ':', len) != nullptr;
    }
    // a '[' or a ']' outside of an IPv6 address in brackets: the compatibility reading takes a '[' or a ']' outside
    // of a host in brackets as Qore 2 did, so that the text of user information can be in the host (ex: the host
    // "password]" of "http://[user:x@password]:1/"); only an IPv6 address in brackets is given (qore#8827)
    if (memchr(host, '[', len) || memchr(host, ']', len)) {
        if (len > 2 && host[0] == '[' && host[len - 1] == ']' && !memchr(host + 1, '[', len - 2)
                && !memchr(host + 1, ']', len - 2)) {
            return !q_msg_host_is_ip_literal(host + 1, len - 2);
        }
        return true;
    }
    if (!memchr(host, ':', len)) {
        return false;
    }
    // an IPv6 address without brackets is given
    return !q_msg_host_is_ip_literal(host, len);
}

bool qore_msg_host_masked(const std::string& host) {
    return qore_msg_host_masked(host.data(), host.size());
}

bool qore_msg_host_masked(const QoreString& host) {
    return qore_msg_host_masked(host.c_str(), host.size());
}

std::string qore_msg_host_text(const char* host) {
    if (!host) {
        return std::string();
    }
    // a C string ends at its first NUL character, so its length is the whole host
    if (qore_msg_host_masked(host, strlen(host))) {
        return "<masked>";
    }
    return qore_msg_text(host);
}

std::string qore_msg_host_text(const std::string& host) {
    if (qore_msg_host_masked(host)) {
        return "<masked>";
    }
    // a host that is not masked has no NUL character
    return qore_msg_text(host.c_str());
}

std::string qore_msg_host_text(const QoreString& host) {
    if (qore_msg_host_masked(host)) {
        return "<masked>";
    }
    // a host that is not masked has no NUL character
    return qore_msg_text(host);
}

// the URL parse modes (qore#8827)
std::atomic<int> qore_global_url_parse_mode{QORE_URL_PARSE_COMPAT};
std::atomic<bool> qore_url_parse_mode_program_set{false};

namespace {
//! The innermost URL parse mode floor of the thread (QoreUrlParseModeFloor), or nullptr
thread_local QoreUrlParseModeFloor* q_url_parse_mode_floor = nullptr;
}

// a thread without a user Program has no calling Program: its floor is recorded with nullptr, and it applies to code
// that again has none (nullptr matches nullptr)
QoreUrlParseModeFloor::QoreUrlParseModeFloor(int floor) : pgm(qore_get_calling_program()), floor(floor),
        prev(q_url_parse_mode_floor) {
    assert(floor >= QORE_URL_PARSE_COMPAT && floor <= QORE_URL_PARSE_STRICT);
    q_url_parse_mode_floor = this;
}

QoreUrlParseModeFloor::~QoreUrlParseModeFloor() {
    // the floors of a thread end in the reverse order of their creation (they are scoped objects)
    assert(q_url_parse_mode_floor == this);
    q_url_parse_mode_floor = prev;
}

int QoreUrlParseModeFloor::getFloor(const QoreProgram* pgm) {
    int rv = -1;
    // normally zero or one entry: a floor of another Program is skipped, so that the floor of a Program applies again
    // in a call back into its code from the scope of a floor of another Program
    for (const QoreUrlParseModeFloor* f = q_url_parse_mode_floor; f; f = f->prev) {
        if (f->pgm == pgm && f->floor > rv) {
            rv = f->floor;
        }
    }
    return rv;
}

bool QoreUrlParseModeFloor::active() {
    return q_url_parse_mode_floor != nullptr;
}

int qore_get_url_parse_mode() {
    // the floors of the thread are checked before the shortcut below, which skips the Program lookup: a floor applies
    // only to the code of the Program that it was set for
    int floor = -1;
    const QoreProgram* pgm = nullptr;
    bool pgm_known = false;
    if (QoreUrlParseModeFloor::active()) {
        pgm = qore_get_calling_program();
        pgm_known = true;
        floor = QoreUrlParseModeFloor::getFloor(pgm);
    }
    int mode = -1;
    // the Program is looked up only once a Program has set a mode, so that the common case costs the thread-local read
    // above and one atomic load
    if (qore_url_parse_mode_program_set.load(std::memory_order_acquire)) {
        if (!pgm_known) {
            pgm = qore_get_calling_program();
        }
        if (pgm) {
            mode = qore_program_get_url_parse_mode(pgm);
        }
    }
    if (mode < 0) {
        mode = qore_global_url_parse_mode.load(std::memory_order_acquire);
    }
    return floor > mode ? floor : mode;
}

static const char* q_url_parse_mode_name(int mode) {
    switch (mode) {
        case QORE_URL_PARSE_COMPAT: return "UrlParseMode::Compat";
        case QORE_URL_PARSE_WARN: return "UrlParseMode::Warn";
        default: return "UrlParseMode::Strict";
    }
}

int qore_check_url_parse_mode_change(int current, int requested, const char* what, ExceptionSink* xsink) {
    if (requested >= current || !qore_caller_restricts_process_control()) {
        return 0;
    }
    xsink->raiseException("URL-PARSE-MODE-ERROR", "%s: code that a restricting sandbox governs, or code acting for "
        "it, can only make the URL parse mode stricter; %s is in effect, and %s was requested", what,
        q_url_parse_mode_name(current), q_url_parse_mode_name(requested));
    return -1;
}

namespace {
//! The record of the URLs reported in the URL parse mode Warn and the queue that the warnings go to (qore#8827)
struct UrlParseWarningRecord {
    std::mutex m;
    //! keyed hashes of the URLs reported, no text of them
    std::unordered_set<uint64_t> seen;
    //! the hashes in the order they were added: the oldest is removed when the record is full
    std::deque<uint64_t> order;
    //! the key of the hashes, set at the first warning
    uint64_t seed = 0;
    bool seeded = false;
    //! the queue that the warnings are pushed to, if any (a reference is held)
    Queue* queue = nullptr;

    // the lock must be held
    void clear() {
        seen.clear();
        order.clear();
    }

    // the lock must be held; returns true if the URL is new and is now remembered
    bool add(const char* url) {
        if (!seeded) {
            try {
                std::random_device rd;
                seed = (static_cast<uint64_t>(rd()) << 32) ^ rd();
            } catch (...) {
                seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count())
                    ^ reinterpret_cast<uintptr_t>(this);
            }
            seeded = true;
        }
        uint64_t key = XXH64(url, strlen(url), seed);
        if (seen.find(key) != seen.end()) {
            return false;
        }
        if (order.size() >= QORE_URL_PARSE_WARNING_RECORD_SIZE) {
            seen.erase(order.front());
            order.pop_front();
        }
        seen.insert(key);
        try {
            order.push_back(key);
        } catch (...) {
            seen.erase(key);
            throw;
        }
        return true;
    }
};

UrlParseWarningRecord& url_parse_warning_record() {
    // never destroyed: a URL can be parsed by code that runs while the static objects of the process are destroyed
    // (qore#8450); its queue is released by qore_url_parse_warning_cleanup()
    static QoreNeverDestroyedLocal<UrlParseWarningRecord> record;
    return record.get();
}

// every child process created with fork() that ends its main program takes the lock in qore_cleanup(); the handler also
// creates the record when the library is loaded, so that no thread can be creating it when the process is copied.  The
// order in which the files are initialized does not matter: the record and the registry of the handlers are created at
// their first use
QoreNeverDestroyed<QoreForkStdMutex> url_parse_warning_fork_handler(url_parse_warning_record().m, QFLR_LEAF,
    "url_parse_warnings");
}

//! reports the warning; \a xsink takes the exceptions of the queue, which are not the caller's
static void q_url_report_parse_warning_intern(const char* err, const std::string& desc, const std::string& origin,
        const char* url, ExceptionSink& xsink) {
    UrlParseWarningRecord& rec = url_parse_warning_record();
    // a warning that code governed by a restricting sandbox triggers (ex: with QURL_MODE_WARN, which such code
    // may give, as it is stricter than Compat) goes only to the queue that the host set: such code could
    // otherwise write to the standard error output of the process without bound, by giving more URLs than the
    // record holds
    bool restricted = qore_caller_restricts_process_control();
    // the reference to the queue taken under the lock is released by the holder, also if an exception is thrown
    ReferenceHolder<Queue> queue(&xsink);
    {
        std::lock_guard<std::mutex> lock(rec.m);
        if (restricted && !rec.queue) {
            // dropped, and not recorded: the URL is reported when code that is not restricted reads it
            return;
        }
        if (!rec.add(url)) {
            return;
        }
        if (rec.queue) {
            rec.queue->ref();
            queue = rec.queue;
        }
    }
    // the description is a fixed text of the library (a message of the strict reading), with no text of the URL: it
    // is one line of bounded length as it is, and it is given whole (a cap would cut a message of the proxy URL
    // parser, which is longer than 256 bytes)
#ifndef NDEBUG
    for (char ch : desc) {
        assert(static_cast<unsigned char>(ch) >= 0x20 && ch != 0x7f);
    }
#endif
    if (!queue) {
        qore_stderr_printf("WARNING: %s: %s: %s\n", err, origin.c_str(), desc.c_str());
        return;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclUrlParseWarningInfo, nullptr), &xsink);
    h->setKeyValue("err", new QoreStringNode(err), &xsink);
    h->setKeyValue("desc", new QoreStringNode(desc), &xsink);
    h->setKeyValue("origin", new QoreStringNode(origin), &xsink);
    // never blocks and respects the maximum size of the queue: a warning that finds the queue full is dropped,
    // and its URL stays in the record (it is not reported again); the queue takes the hash in every other case
    if (qore_queue_ops(*queue).tryPush(&xsink, QoreValue(*h)) != QoreQueue::QTP_FULL) {
        h.release();
    }
}

void q_url_report_parse_warning(const char* err, const std::string& desc, const std::string& origin,
        const char* url) noexcept {
    try {
        ExceptionSink xsink;
        q_url_report_parse_warning_intern(err, desc, origin, url, xsink);
        // an exception of the warning queue (ex: one raised when the last reference to a queue that the host
        // replaced is released) is not the caller's: parsing is not affected by a warning, so it is dropped; the
        // holders of the queue and of the warning are released in the helper, before it is cleared here
        xsink.clear();
    } catch (...) {
        // a warning that cannot be made (no memory) is dropped; parsing is not affected
    }
}

void qore_set_url_parse_warning_queue(Queue* queue, ExceptionSink* xsink) {
    UrlParseWarningRecord& rec = url_parse_warning_record();
    Queue* old;
    {
        std::lock_guard<std::mutex> lock(rec.m);
        old = rec.queue;
        rec.queue = queue;
        rec.clear();
    }
    if (old) {
        old->deref(xsink);
    }
}

void qore_reset_url_parse_warnings() noexcept {
    UrlParseWarningRecord& rec = url_parse_warning_record();
    std::lock_guard<std::mutex> lock(rec.m);
    rec.clear();
}

void qore_url_parse_warning_cleanup(ExceptionSink* xsink) {
    qore_set_url_parse_warning_queue(nullptr, xsink);
}

QoreURL::QoreURL() : priv(new qore_url_private) {
}

QoreURL::QoreURL(const char* url) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url);
    holder.release();
}

QoreURL::QoreURL(const QoreString* url) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url);
    holder.release();
}

QoreURL::QoreURL(const char* url, bool keep_brackets) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url, keep_brackets ? QURL_KEEP_BRACKETS : 0);
    holder.release();
}

QoreURL::QoreURL(const QoreString* url, bool keep_brackets) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url, keep_brackets);
    holder.release();
}

QoreURL::QoreURL(const QoreString* url, bool keep_brackets, ExceptionSink* xsink) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(xsink, url, keep_brackets ? QURL_KEEP_BRACKETS : 0);
    holder.release();
}

QoreURL::QoreURL(const char* url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url, options);
    holder.release();
}

QoreURL::QoreURL(const QoreString& url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url, options);
    holder.release();
}

QoreURL::QoreURL(const std::string& url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(url, options);
    holder.release();
}

QoreURL::QoreURL(ExceptionSink* xsink, const char* url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(xsink, url, options);
    holder.release();
}

QoreURL::QoreURL(ExceptionSink* xsink, const QoreString& url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(xsink, url, options);
    holder.release();
}

QoreURL::QoreURL(ExceptionSink* xsink, const std::string& url, int options) : priv(new qore_url_private) {
    // the destructor does not run when the constructor fails (qore#8772)
    std::unique_ptr<qore_url_private> holder(priv);
    parse(xsink, url, options);
    holder.release();
}

QoreURL::~QoreURL() {
    delete priv;
}

int QoreURL::parse(const char* url) {
    return priv->parse(url);
}

int QoreURL::parse(const QoreString* url) {
    return priv->parse(url->c_str(), url->size(), 0, nullptr);
}

int QoreURL::parse(const char* url, bool keep_brackets) {
    return priv->parse(url, keep_brackets);
}

int QoreURL::parse(const QoreString* url, bool keep_brackets) {
    return priv->parse(url->c_str(), url->size(), keep_brackets ? QURL_KEEP_BRACKETS : 0, nullptr);
}

int QoreURL::parse(const QoreString* url, bool keep_brackets, ExceptionSink* xsink) {
    TempEncodingHelper tmp(url, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    return priv->parse(tmp->c_str(), tmp->size(), keep_brackets ? QURL_KEEP_BRACKETS : 0, xsink);
}

int QoreURL::parse(const char* url, int options) {
    return priv->parse(url, options);
}

int QoreURL::parse(const QoreString& url, int options) {
    return priv->parse(url.c_str(), url.size(), options, nullptr);
}

int QoreURL::parse(const std::string& url, int options) {
    return priv->parse(url.c_str(), url.size(), options, nullptr);
}

int QoreURL::parse(ExceptionSink* xsink, const char* url, int options) {
    return priv->parse(url, options, xsink);
}

int QoreURL::parse(ExceptionSink* xsink, const QoreString& url, int options) {
    TempEncodingHelper tmp(url, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    return priv->parse(tmp->c_str(), tmp->size(), options, xsink);
}

int QoreURL::parse(ExceptionSink* xsink, const std::string& url, int options) {
    // the string must outlive the helper, which keeps a pointer to a string that is already in the target encoding:
    // a temporary QoreString made from the std::string for the call was destroyed before the URL was parsed
    QoreString str(url);
    TempEncodingHelper tmp(str, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    return priv->parse(tmp->c_str(), tmp->size(), options, xsink);
}

bool QoreURL::isValid() const {
    return (priv->host && priv->host->strlen()) || (priv->path && priv->path->strlen());
}

const QoreString* QoreURL::getProtocol() const {
    return priv->protocol;
}

const QoreString* QoreURL::getUserName() const {
    return priv->username;
}

const QoreString* QoreURL::getPassword() const {
    return priv->password;
}

const QoreString* QoreURL::getPath() const {
    return priv->path;
}

const QoreString* QoreURL::getHost() const {
    return priv->host;
}

int QoreURL::getPort() const {
    return priv->port;
}

bool QoreURL::hasPort() const {
    return priv->port_given;
}

// destructive
QoreHashNode* QoreURL::getHash() {
    return priv->getHash();
}

char* QoreURL::take_path() {
    return priv->path ? priv->path->giveBuffer() : nullptr;
}

char* QoreURL::take_username() {
   return priv->username ? priv->username->giveBuffer() : nullptr;
}

char* QoreURL::take_password() {
   return priv->password ? priv->password->giveBuffer() : nullptr;
}

char* QoreURL::take_host() {
   return priv->host ? priv->host->giveBuffer() : nullptr;
}

// checks for cancellation every 100 iterations of a loop over a URI reference, if an exception sink is given
class UriCancelCheck {
public:
    DLLLOCAL UriCancelCheck(ExceptionSink* xsink) : xsink(xsink) {
    }

    //! returns true if the operation was cancelled, in which case an exception has been raised
    DLLLOCAL bool operator()() {
        return xsink && !(++count % 100) && qore_check_cancel(xsink, "URI reference processing");
    }

private:
    ExceptionSink* xsink;
    unsigned count = 0;
};

bool QoreUriReference::isValidAuthority(const std::string& authority) {
    const char* p = authority.data();
    const char* end = p + authority.size();
    for (; p < end; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '%') {
            if (end - p < 3 || !qore_isxdigit(p[1])
                    || !qore_isxdigit(p[2])) {
                return false;
            }
            p += 2;
            continue;
        }
        if (c <= 0x20 || c == 0x7f || c == '"' || c == '<' || c == '>' || c == '\\' || c == '^' || c == '`'
                || c == '{' || c == '|' || c == '}') {
            return false;
        }
    }
    return true;
}

bool QoreUriReference::isValidScheme(const char* str, size_t len) {
    // RFC 3986 section 3.1: scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ), where ALPHA and DIGIT are ASCII
    // (RFC 5234 appendix B.1); the check is explicit, as the ctype functions also accept other letters in some locales
    // (qore#8959)
    auto is_alpha = [] (unsigned char c) -> bool {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    if (!len || !is_alpha(static_cast<unsigned char>(str[0]))) {
        return false;
    }
    for (size_t i = 1; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(str[i]);
        if (!is_alpha(c) && !(c >= '0' && c <= '9') && c != '+' && c != '-' && c != '.') {
            return false;
        }
    }
    return true;
}

void QoreUriReference::parse(const char* str, size_t len, ExceptionSink* xsink) {
    *this = QoreUriReference();
    const char* p = str;
    const char* end = str + len;
    UriCancelCheck cancelled(xsink);

    // RFC 3986 appendix B: ^(([^:/?#]+):)?(//([^/?#]*))?([^?#]*)(\?([^#]*))?(#(.*))?
    const char* q = p;
    while (q < end && *q != ':' && *q != '/' && *q != '?' && *q != '#') {
        if (cancelled()) {
            return;
        }
        ++q;
    }
    if (q < end && *q == ':' && isValidScheme(p, q - p)) {
        scheme.assign(p, q - p);
        has_scheme = true;
        p = q + 1;
    }

    if (end - p >= 2 && p[0] == '/' && p[1] == '/') {
        p += 2;
        q = p;
        while (q < end && *q != '/' && *q != '?' && *q != '#') {
            if (cancelled()) {
                return;
            }
            ++q;
        }
        authority.assign(p, q - p);
        has_authority = true;
        p = q;
    }

    q = p;
    while (q < end && *q != '?' && *q != '#') {
        if (cancelled()) {
            return;
        }
        ++q;
    }
    path.assign(p, q - p);
    p = q;

    if (p < end && *p == '?') {
        ++p;
        q = p;
        while (q < end && *q != '#') {
            if (cancelled()) {
                return;
            }
            ++q;
        }
        query.assign(p, q - p);
        has_query = true;
        p = q;
    }

    if (p < end && *p == '#') {
        ++p;
        fragment.assign(p, end - p);
        has_fragment = true;
    }
}

std::string QoreUriReference::compose(bool include_fragment, bool encode, ExceptionSink* xsink) const {
    // RFC 3986 section 5.3
    std::string rv;
    if (has_scheme) {
        rv += scheme;
        rv += ':';
    }
    if (has_authority) {
        rv += "//";
        rv += authority;
    } else if (path.size() >= 2 && path[0] == '/' && path[1] == '/') {
        // without an authority, a path cannot start with "//" (RFC 3986 section 3.3), as it would be taken for one;
        // the dot segment keeps the path equivalent
        rv += "/.";
    }
    if (encode) {
        appendEncoded(rv, path, xsink);
    } else {
        rv += path;
    }
    if (has_query) {
        rv += '?';
        if (encode) {
            appendEncoded(rv, query, xsink);
        } else {
            rv += query;
        }
    }
    if (include_fragment && has_fragment) {
        rv += '#';
        if (encode) {
            appendEncoded(rv, fragment, xsink);
        } else {
            rv += fragment;
        }
    }
    return rv;
}

void QoreUriReference::appendEncoded(std::string& out, const std::string& in, ExceptionSink* xsink) {
    UriCancelCheck cancelled(xsink);
    for (unsigned char c : in) {
        if (cancelled()) {
            return;
        }
        if (c <= 0x20 || c >= 0x7f || c == '"' || c == '<' || c == '>' || c == '\\' || c == '^' || c == '`'
                || c == '{' || c == '|' || c == '}') {
            char buf[4];
            snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
}

bool QoreUriReference::hasColonInFirstRelativeSegment() const {
    if (has_scheme || has_authority || path.empty() || path[0] == '/') {
        return false;
    }
    size_t end = path.find('/');
    return path.find(':') < end;
}

std::string QoreUriReference::removeRelativeDotSegments(const std::string& path, ExceptionSink* xsink) {
    UriCancelCheck cancelled(xsink);
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        if (cancelled()) {
            return std::string();
        }
        size_t end = path.find('/', start);
        bool last = end == std::string::npos;
        std::string seg = path.substr(start, last ? std::string::npos : end - start);
        if (seg == "." || seg == "..") {
            if (seg == "..") {
                if (!out.empty() && out.back() != "..") {
                    out.pop_back();
                } else {
                    out.push_back("..");
                }
            }
            // a final dot segment names a directory
            if (last) {
                out.push_back(std::string());
            }
        } else {
            out.push_back(std::move(seg));
        }
        if (last) {
            break;
        }
        start = end + 1;
    }
    std::string rv;
    for (size_t i = 0; i < out.size(); ++i) {
        if (cancelled()) {
            return std::string();
        }
        if (i) {
            rv += '/';
        }
        rv += out[i];
    }
    if (rv.empty() && !path.empty()) {
        // the path named the current directory; an empty path would be a same-document reference
        return "./";
    }
    // a colon in the first segment would make the path look like a scheme (RFC 3986 section 4.2)
    size_t first_end = rv.find('/');
    if (rv.find(':') < first_end) {
        rv.insert(0, "./");
    }
    return rv;
}

// removes the last segment and its preceding "/", if any, from the output buffer
static void uri_remove_last_segment(std::string& out) {
    size_t pos = out.rfind('/');
    if (pos == std::string::npos) {
        out.clear();
    } else {
        out.resize(pos);
    }
}

std::string QoreUriReference::removeDotSegments(const std::string& path, ExceptionSink* xsink) {
    // RFC 3986 section 5.2.4; the letters below refer to the steps in the RFC
    UriCancelCheck cancelled(xsink);
    std::string in(path);
    std::string out;
    size_t i = 0;
    while (i < in.size()) {
        if (cancelled()) {
            return std::string();
        }
        size_t rem = in.size() - i;
        // A: remove a "../" or "./" prefix
        if (!in.compare(i, 3, "../")) {
            i += 3;
            continue;
        }
        if (!in.compare(i, 2, "./")) {
            i += 2;
            continue;
        }
        // B: replace a "/./" prefix or a complete "/." segment with "/"
        if (!in.compare(i, 3, "/./")) {
            i += 2;
            continue;
        }
        if (rem == 2 && !in.compare(i, 2, "/.")) {
            in.replace(i, 2, "/");
            continue;
        }
        // C: replace a "/../" prefix or a complete "/.." segment with "/" and remove the last output segment
        if (!in.compare(i, 4, "/../")) {
            i += 3;
            uri_remove_last_segment(out);
            continue;
        }
        if (rem == 3 && !in.compare(i, 3, "/..")) {
            in.replace(i, 3, "/");
            uri_remove_last_segment(out);
            continue;
        }
        // D: remove a remaining "." or ".."
        if ((rem == 1 && in[i] == '.') || (rem == 2 && !in.compare(i, 2, ".."))) {
            break;
        }
        // E: move the first path segment, including any initial "/", to the output
        size_t start = i;
        if (in[i] == '/') {
            ++i;
        }
        size_t next = in.find('/', i);
        if (next == std::string::npos) {
            next = in.size();
        }
        out.append(in, start, next - start);
        i = next;
    }
    return out;
}

// RFC 3986 section 5.2.3
static std::string uri_merge_paths(const QoreUriReference& base, const std::string& ref_path) {
    if (base.has_authority && base.path.empty()) {
        return "/" + ref_path;
    }
    size_t pos = base.path.rfind('/');
    if (pos == std::string::npos) {
        return ref_path;
    }
    return base.path.substr(0, pos + 1) + ref_path;
}

QoreUriReference QoreUriReference::resolve(const QoreUriReference& ref, ExceptionSink* xsink) const {
    // RFC 3986 section 5.2.2, strict parser
    QoreUriReference t;
    // true if dot segments have to be removed from t.path
    bool remove_dots = true;
    if (ref.has_scheme) {
        t.scheme = ref.scheme;
        t.has_scheme = true;
        t.authority = ref.authority;
        t.has_authority = ref.has_authority;
        t.path = ref.path;
        t.query = ref.query;
        t.has_query = ref.has_query;
    } else {
        if (ref.has_authority) {
            t.authority = ref.authority;
            t.has_authority = true;
            t.path = ref.path;
            t.query = ref.query;
            t.has_query = ref.has_query;
        } else {
            if (ref.path.empty()) {
                t.path = path;
                remove_dots = false;
                if (ref.has_query) {
                    t.query = ref.query;
                    t.has_query = true;
                } else {
                    t.query = query;
                    t.has_query = has_query;
                }
            } else {
                t.path = ref.path[0] == '/' ? ref.path : uri_merge_paths(*this, ref.path);
                t.query = ref.query;
                t.has_query = ref.has_query;
            }
            t.authority = authority;
            t.has_authority = has_authority;
        }
        t.scheme = scheme;
        t.has_scheme = has_scheme;
    }
    if (remove_dots) {
        // a relative target (only possible with a relative base) keeps the ".." segments it cannot remove
        t.path = (!t.has_scheme && !t.has_authority && (t.path.empty() || t.path[0] != '/'))
            ? removeRelativeDotSegments(t.path, xsink)
            : removeDotSegments(t.path, xsink);
    }
    t.fragment = ref.fragment;
    t.has_fragment = ref.has_fragment;
    return t;
}

std::string QoreUriReference::getRequestTarget() const {
    std::string rv = path.empty() ? std::string("/") : path;
    if (has_query) {
        rv += '?';
        rv += query;
    }
    return rv;
}

bool QoreUriReference::isScheme(const char* str) const {
    return has_scheme && !qore_ascii_strcasecmp(scheme.c_str(), str);
}

// checks a URI reference for the octets that cannot appear in one
static int uri_check_strict(const char* what, const QoreString& value, ExceptionSink* xsink) {
    const char* p = value.c_str();
    size_t len = value.size();
    UriCancelCheck cancelled(xsink);
    for (size_t i = 0; i < len; ++i) {
        if (cancelled()) {
            return -1;
        }
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c <= 0x20 || c == 0x7f) {
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has an invalid character (code %d) at byte offset %lld; "
                "a URI reference cannot contain control or space characters", what, (int)c, (long long)i);
            return -1;
        }
        if (c == '%' && (i + 2 >= len || !qore_isxdigit(p[i + 1])
                || !qore_isxdigit(p[i + 2]))) {
            // no text of a reference that is refused is given, also not with its password masked (qore#8959)
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has a malformed percent-encoded octet at byte offset "
                "%lld", what, (long long)i);
            return -1;
        }
    }
    return 0;
}

// RFC 3986 section 2.3: unreserved = ALPHA / DIGIT / "-" / "." / "_" / "~"
// the ctype functions are not used here: they are locale-dependent for octets >= 0x80, which are decided by the
// IRI policy instead, not by the C library's idea of a letter
static inline bool uri_is_alpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static inline bool uri_is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static inline bool uri_is_hexdig(unsigned char c) {
    return uri_is_digit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
}

static inline bool uri_is_unreserved(unsigned char c) {
    return uri_is_alpha(c) || uri_is_digit(c) || c == '-' || c == '.' || c == '_' || c == '~';
}

// RFC 3986 section 2.2: sub-delims
static inline bool uri_is_sub_delim(unsigned char c) {
    switch (c) {
        case '!':
        case '$':
        case '&':
        case '\'':
        case '(':
        case ')':
        case '*':
        case '+':
        case ',':
        case ';':
        case '=':
            return true;
        default:
            return false;
    }
}

//! Validates one component: unreserved / pct-encoded / sub-delims / the ASCII octets in @p extra
/** @param extra the delimiters the component's production allows on top of the common set, as a NUL-terminated
    ASCII string; a segment allows ":@", a query or fragment ":@/?", userinfo ":", and a reg-name none
*/
static int uri_check_chars(const char* what, const char* part, const std::string& value, const char* extra,
        bool ascii_only, ExceptionSink* xsink) {
    const char* p = value.data();
    const size_t len = value.size();
    UriCancelCheck cancelled(xsink);
    for (size_t i = 0; i < len; ++i) {
        if (cancelled()) {
            return -1;
        }
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c == '%') {
            // uri_check_strict() has already proven every escape in the whole reference well formed; this keeps
            // validate() usable on its own
            if (i + 2 >= len || !uri_is_hexdig(static_cast<unsigned char>(p[i + 1]))
                    || !uri_is_hexdig(static_cast<unsigned char>(p[i + 2]))) {
                xsink->raiseException("RESOLVE-URL-ERROR", "%s has a malformed percent-encoded octet in its %s",
                    what, part);
                return -1;
            }
            i += 2;
            continue;
        }
        if (c >= 0x80) {
            if (!ascii_only) {
                // accepted as an IRI character (RFC 3987 section 2.2)
                continue;
            }
            // the octet is not given, as it can be part of a password (qore#8827)
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has a non-ASCII octet in its %s; a URI can only "
                "contain ASCII, and RESOLVE_URL_ASCII was given", what, part);
            return -1;
        }
        if (uri_is_unreserved(c) || uri_is_sub_delim(c) || (c && strchr(extra, c))) {
            continue;
        }
        // the class of the character is given, not the character, which can be part of a password (qore#8827)
        const char* kind = (c < 0x20 || c == 0x7f) ? "a control character" : (c == ' ' ? "a space"
            : "a character that must be percent-encoded");
        xsink->raiseException("RESOLVE-URL-ERROR", "%s has an invalid character (%s) in its %s; RFC 3986 does not "
            "allow it there", what, kind, part);
        return -1;
    }
    return 0;
}

//! Returns true if @p s matches the RFC 3986 \c IPv4address production
/** Leading zeros are not allowed, so \c "010.0.0.1" is not an IPv4 address; as a host it is still a valid
    \c reg-name, and this is only reached for the \c ls32 tail of an IPv6 address
*/
static bool uri_is_ipv4(const char* p, size_t len) {
    unsigned octets = 0;
    size_t i = 0;
    while (i < len) {
        const size_t start = i;
        while (i < len && uri_is_digit(static_cast<unsigned char>(p[i]))) {
            ++i;
        }
        const size_t dlen = i - start;
        // dec-octet = DIGIT / %x31-39 DIGIT / "1" 2DIGIT / "2" %x30-34 DIGIT / "25" %x30-35
        if (!dlen || dlen > 3 || (dlen > 1 && p[start] == '0')) {
            return false;
        }
        unsigned v = 0;
        for (size_t j = 0; j < dlen; ++j) {
            v = v * 10 + static_cast<unsigned>(p[start + j] - '0');
        }
        if (v > 255 || ++octets > 4) {
            return false;
        }
        if (i == len) {
            break;
        }
        if (p[i] != '.' || ++i == len) {
            return false;
        }
    }
    return octets == 4;
}

//! Counts the 16-bit groups in one side of an IPv6 address, or -1 if a group is malformed
/** @param allow_ipv4_tail true for the side that ends the address, where the last group can be an \c IPv4address
    (the \c ls32 production) and then counts as two groups
*/
static int uri_ipv6_groups(const std::string& s, bool allow_ipv4_tail) {
    if (s.empty()) {
        return 0;
    }
    int groups = 0;
    size_t pos = 0;
    while (true) {
        const size_t next = s.find(':', pos);
        const bool last = next == std::string::npos;
        const std::string g = s.substr(pos, last ? std::string::npos : next - pos);
        if (last && allow_ipv4_tail && g.find('.') != std::string::npos) {
            return uri_is_ipv4(g.data(), g.size()) ? groups + 2 : -1;
        }
        // h16 = 1*4HEXDIG
        if (g.empty() || g.size() > 4) {
            return -1;
        }
        for (const char c : g) {
            if (!uri_is_hexdig(static_cast<unsigned char>(c))) {
                return -1;
            }
        }
        ++groups;
        if (last) {
            return groups;
        }
        pos = next + 1;
    }
}

//! Returns true if @p s matches the RFC 3986 \c IPv6address production
/** The grammar bounds a valid address at 45 octets ("ffff:ffff:ffff:ffff:ffff:ffff:255.255.255.255"), so a longer
    string is rejected without scanning it and every loop below is bounded
*/
static bool uri_is_ipv6(const std::string& s) {
    if (s.size() > 45) {
        return false;
    }
    const size_t dbl = s.find("::");
    if (dbl == std::string::npos) {
        return uri_ipv6_groups(s, true) == 8;
    }
    // at most one group of zeros may be elided
    if (s.find("::", dbl + 2) != std::string::npos) {
        return false;
    }
    const int left = uri_ipv6_groups(s.substr(0, dbl), false);
    const int right = uri_ipv6_groups(s.substr(dbl + 2), true);
    return left >= 0 && right >= 0 && left + right <= 7;
}

//! Returns true if @p s matches the RFC 3986 \c IPvFuture production
/** Unlike IPv6address this is unbounded, so the scan checks for cancellation; when it is cancelled the exception
    is in @p xsink and the caller must not raise its own
*/
static bool uri_is_ipvfuture(const std::string& s, ExceptionSink* xsink) {
    // IPvFuture = "v" 1*HEXDIG "." 1*( unreserved / sub-delims / ":" )
    if (s.size() < 4 || (s[0] != 'v' && s[0] != 'V')) {
        return false;
    }
    // both scans below are over the unbounded bracket content, so both check for cancellation
    UriCancelCheck cancelled(xsink);
    size_t i = 1;
    while (i < s.size() && uri_is_hexdig(static_cast<unsigned char>(s[i]))) {
        if (cancelled()) {
            return false;
        }
        ++i;
    }
    if (i == 1 || i >= s.size() || s[i] != '.' || ++i >= s.size()) {
        return false;
    }
    for (; i < s.size(); ++i) {
        if (cancelled()) {
            return false;
        }
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!uri_is_unreserved(c) && !uri_is_sub_delim(c) && c != ':') {
            return false;
        }
    }
    return true;
}

//! Validates an authority: [ userinfo "@" ] host [ ":" port ]
static int uri_check_authority(const char* what, const std::string& authority, bool ascii_only,
        ExceptionSink* xsink) {
    std::string rest = authority;
    // userinfo cannot itself contain "@", so the last one is the delimiter either way: splitting earlier would
    // only move the extra "@" into the host, where reg-name rejects it
    const size_t at = rest.rfind('@');
    if (at != std::string::npos) {
        if (uri_check_chars(what, "userinfo", rest.substr(0, at), ":", ascii_only, xsink)) {
            return -1;
        }
        rest.erase(0, at + 1);
    }

    // find where the host ends: an IP literal contains colons, so the port delimiter is the colon after its "]"
    size_t host_end;
    if (!rest.empty() && rest[0] == '[') {
        const size_t close = rest.find(']');
        if (close == std::string::npos) {
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has an unterminated IP literal in its authority; "
                "RFC 3986 requires \"[\" ( IPv6address / IPvFuture ) \"]\"", what);
            return -1;
        }
        host_end = close + 1;
        if (host_end < rest.size() && rest[host_end] != ':') {
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has characters after the IP literal in its "
                "authority; only a \":\" port can follow \"]\"", what);
            return -1;
        }
    } else {
        host_end = rest.find(':');
        if (host_end == std::string::npos) {
            host_end = rest.size();
        }
    }

    if (host_end < rest.size()) {
        // port = *DIGIT
        const std::string port = rest.substr(host_end + 1);
        UriCancelCheck cancelled(xsink);
        for (size_t i = 0; i < port.size(); ++i) {
            if (cancelled()) {
                return -1;
            }
            if (!uri_is_digit(static_cast<unsigned char>(port[i]))) {
                // the port text is not given: when a raw '#', '?' or '/' in a password ends the authority before its
                // '@', the "port" is the start of the password (qore#8827)
                xsink->raiseException("RESOLVE-URL-ERROR", "%s has an invalid port in its authority; RFC 3986 "
                    "allows only digits", what);
                return -1;
            }
        }
    }

    const std::string host = rest.substr(0, host_end);
    if (!host.empty() && host[0] == '[') {
        // host_end was set from the "]", so the literal is delimited here
        const std::string lit = host.substr(1, host.size() - 2);
        if (!uri_is_ipv6(lit) && !uri_is_ipvfuture(lit, xsink)) {
            if (*xsink) {
                return -1;
            }
            // the text in the brackets is not given: when a raw '#', '?' or '/' in a password ends the authority
            // before its '@', it can be a user name and a password in brackets (qore#8827)
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has an invalid IP literal in its authority; RFC 3986 "
                "requires an IPv6address or an IPvFuture", what);
            return -1;
        }
        return 0;
    }
    // host = IPv4address / reg-name; a reg-name accepts every IPv4address, so only the character set is checked
    return uri_check_chars(what, "host", host, "", ascii_only, xsink);
}

//! Validates a path in the context of its reference
static int uri_check_path(const char* what, const QoreUriReference& ref, bool ascii_only,
        ExceptionSink* xsink) {
    if (ref.has_authority) {
        // path-abempty = *( "/" segment )
        if (!ref.path.empty() && ref.path[0] != '/') {
            xsink->raiseException("RESOLVE-URL-ERROR", "%s has an authority and a path that does not begin "
                "with \"/\"; RFC 3986 requires path-abempty there", what);
            return -1;
        }
    } else if (ref.path.size() >= 2 && ref.path[0] == '/' && ref.path[1] == '/') {
        // without an authority a path cannot begin with "//" (RFC 3986 section 3.3): it would be read back as one
        xsink->raiseException("RESOLVE-URL-ERROR", "%s has no authority and a path that begins with \"//\"; "
            "it would be taken for an authority", what);
        return -1;
    }
    // every segment is *pchar and "/" separates them; the extra rule for the first segment of a relative-path
    // reference (segment-nz-nc, which has no colon) is reported by hasColonInFirstRelativeSegment()
    return uri_check_chars(what, "path", ref.path, ":@/", ascii_only, xsink);
}

int QoreUriReference::validate(const char* what, bool ascii_only, ExceptionSink* xsink) const {
    if (has_scheme && !isValidScheme(scheme.c_str(), scheme.size())) {
        // the scheme is not given: text that is not a scheme can be a user name (qore#8827)
        xsink->raiseException("RESOLVE-URL-ERROR", "%s has an invalid scheme; RFC 3986 requires "
            "ALPHA *( ALPHA / DIGIT / \"+\" / \"-\" / \".\" )", what);
        return -1;
    }
    if (has_authority && uri_check_authority(what, authority, ascii_only, xsink)) {
        return -1;
    }
    if (uri_check_path(what, *this, ascii_only, xsink)) {
        return -1;
    }
    // query = fragment = *( pchar / "/" / "?" )
    if (has_query && uri_check_chars(what, "query", query, ":@/?", ascii_only, xsink)) {
        return -1;
    }
    if (has_fragment && uri_check_chars(what, "fragment", fragment, ":@/?", ascii_only, xsink)) {
        return -1;
    }
    return 0;
}

QoreStringNode* qore_resolve_url(const QoreString& base, const QoreString& reference, int options,
        ExceptionSink* xsink) {
    TempEncodingHelper b(base, QCS_UTF8, xsink);
    if (*xsink) {
        return nullptr;
    }
    TempEncodingHelper r(reference, QCS_UTF8, xsink);
    if (*xsink) {
        return nullptr;
    }
    // QRU_ASCII refines the strict check rather than acting on its own, so it implies it
    const bool ascii_only = options & QRU_ASCII;
    const bool strict = (options & QRU_STRICT) || ascii_only;
    if (strict && (uri_check_strict("base URI", **b, xsink) || uri_check_strict("URI reference", **r, xsink))) {
        return nullptr;
    }

    QoreUriReference base_ref;
    base_ref.parse(b->c_str(), b->size(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!base_ref.has_scheme && !(options & QRU_RELATIVE_BASE)) {
        xsink->raiseException("RESOLVE-URL-ERROR", "base URI has no scheme; a base URI must be absolute");
        return nullptr;
    }
    QoreUriReference ref;
    ref.parse(r->c_str(), r->size(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (strict) {
        if (base_ref.hasColonInFirstRelativeSegment()) {
            xsink->raiseException("RESOLVE-URL-ERROR", "base URI is a relative-path reference whose first "
                "segment contains a colon");
            return nullptr;
        }
        if (ref.hasColonInFirstRelativeSegment()) {
            xsink->raiseException("RESOLVE-URL-ERROR", "URI reference is a relative-path reference whose "
                "first segment contains a colon; prefix it with \"./\"");
            return nullptr;
        }
        // the octet scan above only rejects what can appear nowhere; this is the component grammar itself
        if (base_ref.validate("base URI", ascii_only, xsink)
                || ref.validate("URI reference", ascii_only, xsink)) {
            return nullptr;
        }
    }

    QoreUriReference resolved = base_ref.resolve(ref, xsink);
    if (*xsink) {
        return nullptr;
    }
    std::string target = resolved.compose(!(options & QRU_NO_FRAGMENT), options & QRU_ENCODE, xsink);
    if (*xsink) {
        return nullptr;
    }
    return new QoreStringNode(target.data(), target.size(), QCS_UTF8);
}
