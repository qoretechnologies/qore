/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpHeaderTokens.h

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

#ifndef _QORE_INTERN_QOREHTTPHEADERTOKENS_H
#define _QORE_INTERN_QOREHTTPHEADERTOKENS_H

#include "qore/Qore.h"

#include <cstring>

//! Returns true if a comma-separated token list has the given token, compared case-insensitively
/** @param p the start of the list
    @param end the end of the list
    @param token the token to find
    @param token_len the length of \a token
    @param protocol_version true if the token can have a "/version" suffix
*/
inline bool q_http_header_str_has_token(const char* p, const char* end, const char* token, size_t token_len,
        bool protocol_version) {
    while (p < end) {
        const char* comma = static_cast<const char*>(memchr(p, ',', end - p));
        const char* elem_end = comma ? comma : end;
        // trim optional whitespace
        while (p < elem_end && (*p == ' ' || *p == '\t')) {
            ++p;
        }
        const char* e = elem_end;
        while (e > p && (e[-1] == ' ' || e[-1] == '\t')) {
            --e;
        }
        size_t len = e - p;
        if (len >= token_len && !qore_ascii_strncasecmp(p, token, token_len)
                && (len == token_len || (protocol_version && p[token_len] == '/'))) {
            return true;
        }
        p = comma ? comma + 1 : end;
    }
    return false;
}

//! Returns true if a header value has the given token, compared case-insensitively
/** The value is a comma-separated token list (RFC 9110 section 5.6.1) given as a string, as a list of values, which
    are sent as repeated headers, or as another value, which is sent as a string; with \a protocol_version, a token
    also matches with a "/version" suffix, as in the \c Upgrade header (RFC 9110 section 7.8)

    @param v the value of the header
    @param token the token to find
    @param protocol_version true if the token can have a "/version" suffix
*/
inline bool q_http_header_has_token(const QoreValue& v, const char* token, bool protocol_version) {
    qore_type_t t = v.getType();
    // a string, the usual case, is read in place; it can be an inline short string, which has no node
    if (t == NT_STRING) {
        QoreStringDataHelper str(v);
        const char* p = str.c_str();
        return q_http_header_str_has_token(p, p + str.size(), token, strlen(token), protocol_version);
    }
    if (t == NT_LIST) {
        ConstListIterator li(v.get<const QoreListNode>());
        while (li.next()) {
            if (li.getValue().getType() != NT_LIST
                    && q_http_header_has_token(li.getValue(), token, protocol_version)) {
                return true;
            }
        }
        return false;
    }
    QoreStringValueHelper str(v);
    const char* p = str->c_str();
    return q_http_header_str_has_token(p, p + str->size(), token, strlen(token), protocol_version);
}

#endif
