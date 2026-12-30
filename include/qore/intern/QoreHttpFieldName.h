/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpFieldName.h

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

#ifndef _QORE_INTERN_QOREHTTPFIELDNAME_H
#define _QORE_INTERN_QOREHTTPFIELDNAME_H

// the HTTP field name rule (an ASCII HTTP token, RFC 9110 section 5.6.2), with the standard library only, so that the
// HTTP fast routes, which are built without the rest of the library for their tests, use the same definition as the
// other HTTP writers (q_check_http_field_name())

#include <cassert>
#include <cstring>
#include <string>

//! the characters of an HTTP token (RFC 9110 section 5.6.2): one entry for each byte value, so that a name is checked
//! with one load for each byte (field names are checked for every field that is sent)
struct QoreHttpTcharTable {
    bool tchar[256] = {};

    constexpr QoreHttpTcharTable() {
        for (unsigned c = '0'; c <= '9'; ++c) {
            tchar[c] = true;
        }
        for (unsigned c = 'a'; c <= 'z'; ++c) {
            tchar[c] = true;
            tchar[c - 'a' + 'A'] = true;
        }
        for (const char* p = "!#$%&'*+-.^_`|~"; *p; ++p) {
            tchar[static_cast<unsigned char>(*p)] = true;
        }
    }
};

inline constexpr QoreHttpTcharTable q_http_tchar_table;

//! returns the offset of the first byte of a field name that is not a character of an HTTP token, or its length if
//! it is a token
inline size_t q_http_token_end(const char* name, size_t len) {
    assert(name || !len);
    const unsigned char* p = reinterpret_cast<const unsigned char*>(name);
    size_t i = 0;
    while (i < len && q_http_tchar_table.tchar[p[i]]) {
        ++i;
    }
    return i;
}

//! gives the text of the error of an HTTP header field name that is not allowed; the text gives no character of the
//! name (a value or a secret can be in it: a field given as "name: value"), only its length and the offset of its
//! first byte that is not allowed
/** @param pseudo_ok true for the fields of an HTTP/2 or HTTP/3 request, which can have the pseudo-header fields of a
    request

    @return 0 if the name can be sent (\a desc is not changed), -1 if not, with the text of the error in \a desc
*/
inline int q_http_field_name_desc(const char* name, size_t name_len, bool pseudo_ok, std::string& desc) {
    assert(name || !name_len);
    if (name_len && name[0] == ':') {
        // the pseudo-header fields of an HTTP/2 or HTTP/3 request (RFC 9113 section 8.3.1, RFC 9114 section 4.3.1,
        // RFC 8441 section 4); a response is given no pseudo-header field, which the session makes (a push promise
        // accepts :authority and :scheme)
        static constexpr const char* request_pseudo[] = {":authority", ":method", ":path", ":protocol", ":scheme"};
        if (pseudo_ok) {
            for (const char* pseudo : request_pseudo) {
                if (strlen(pseudo) == name_len && !memcmp(pseudo, name, name_len)) {
                    return 0;
                }
            }
        }
        desc = "an HTTP header field name (" + std::to_string(name_len) + " bytes) is a pseudo-header field that "
            "cannot be given here; " + (pseudo_ok
                ? "only :authority, :method, :path, :protocol and :scheme can be given for a request"
                : "no pseudo-header field can be given for a response or push promise");
        return -1;
    }
    // a name with a separator, white space, ':' or a control character could end the field and start another one, or
    // be read as another field by a server that trims or maps characters (ex: "Host " as Host), and one with a
    // character that is not ASCII is not allowed over HTTP/2 and HTTP/3 (RFC 9113 section 8.2.1, RFC 9114 section
    // 4.2) and could be folded to another field by a peer (ex: "ho\u017ft" to "HOST"); an empty name has no byte that
    // is not allowed, so no offset is given
    if (!name_len) {
        desc = "an HTTP header field name is empty (0 bytes); a name is an HTTP token";
        return -1;
    }
    size_t end = q_http_token_end(name, name_len);
    if (end != name_len) {
        desc = "an HTTP header field name is not an HTTP token (" + std::to_string(name_len) + " bytes, first byte "
            "that is not allowed at offset " + std::to_string(end) + ")";
        return -1;
    }
    return 0;
}

#endif
