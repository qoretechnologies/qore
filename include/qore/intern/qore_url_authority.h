/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_url_authority.h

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

#ifndef _QORE_INTERN_QORE_URL_AUTHORITY_H
#define _QORE_INTERN_QORE_URL_AUTHORITY_H

#include <cstring>
#include <string>

// the host of a URL, a connection or a request target is kept without brackets (QoreURL removes them from an IPv6
// address literal); where it is written back into an authority (a URL, a Host header, an HTTP/2 or HTTP/3
// ":authority" pseudo-header, a CONNECT target), an IPv6 address literal must be enclosed in brackets (RFC 3986
// section 3.2.2, RFC 9110 section 7.2; qore#8645).  A host name or an IPv4 address never contains a colon.

//! returns true if the given host is an IPv6 address literal without brackets
static inline bool qore_url_host_needs_brackets(const char* host, size_t len) {
    return len && host[0] != '[' && memchr(host, ':', len);
}

//! appends the given host as it is written in an authority: an IPv6 address literal in brackets
static inline void qore_append_url_host(std::string& out, const char* host, size_t len) {
    if (qore_url_host_needs_brackets(host, len)) {
        out += '[';
        out.append(host, len);
        out += ']';
    } else {
        out.append(host, len);
    }
}

//! returns the given host as it is written in an authority: an IPv6 address literal in brackets
static inline std::string qore_url_host(const std::string& host) {
    std::string rv;
    qore_append_url_host(rv, host.c_str(), host.size());
    return rv;
}

//! returns the authority "host:port" for the given host and port, with an IPv6 address literal in brackets
/** @param host the host, without brackets for an IPv6 address literal (brackets already present are kept)
    @param port the port; if not positive, no port is added
*/
static inline std::string qore_url_authority(const std::string& host, int port) {
    std::string rv = qore_url_host(host);
    if (port > 0) {
        rv += ':';
        rv += std::to_string(port);
    }
    return rv;
}

#endif
