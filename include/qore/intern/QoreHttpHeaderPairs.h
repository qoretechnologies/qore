/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpHeaderPairs.h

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

#ifndef _QORE_INTERN_QOREHTTPHEADERPAIRS_H
#define _QORE_INTERN_QOREHTTPHEADERPAIRS_H

#include <qore/common.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <strings.h>
#include <utility>
#include <vector>

class ExceptionSink;
class QoreHashNode;

//! HTTP header fields as name/value pairs in order
/** A name can occur more than once: a header with several values, such as \c Set-Cookie, is one field per value
    and must never be combined into one field.  HTTP/2 and HTTP/3 header blocks are built from this type.
*/
typedef std::vector<std::pair<std::string, std::string>> qore_http_header_pairs_t;

//! Appends the header fields of a %Qore header hash
/** A list value gives one field per element; string, integer, float, number, and boolean values are formatted as
    for HTTP/1.x messages, a string as UTF-8 text (converted from its encoding, so that the fields can be checked as
    text when they are submitted: q_check_http_fields()), a date value as the HTTP/1.1 client writes it (its string
    form), and values of other types are ignored, as for HTTP/1.x messages.  A string in UTF-8 is given as its bytes,
    also bytes that are not valid UTF-8 (obs-text), as over HTTP/1.1.

    @param headers the header hash; may be nullptr
    @param out the fields are appended here
    @param text_error set to the error of the first string value that cannot be converted to UTF-8 (which is given
    as its bytes), if any; the caller raises it (qore_raise_http_header_text_error()) before anything is sent
*/
DLLLOCAL void qore_get_http_header_pairs(const QoreHashNode* headers, qore_http_header_pairs_t& out,
        std::string& text_error);

//! Appends the header fields of a %Qore header hash; raises the error of a string that cannot be converted to UTF-8
/** @return 0 if every field was appended, -1 if a string value cannot be converted, and an exception was raised
    (\c HTTP-HEADER-ERROR); the fields are then not to be sent
*/
DLLLOCAL int qore_get_http_header_pairs(const QoreHashNode* headers, qore_http_header_pairs_t& out,
        ExceptionSink* xsink);

//! Raises the error that qore_get_http_header_pairs() gave in \a text_error, if any
/** @return 0 if \a text_error is empty, -1 if not and an exception was raised (\c HTTP-HEADER-ERROR)
*/
DLLLOCAL int qore_raise_http_header_text_error(const std::string& text_error, ExceptionSink* xsink);

//! Builds an HTTP/2 request header block and extracts the required method and path; returns -1 on error.
DLLLOCAL int qore_get_http2_request_headers(const QoreHashNode* headers, std::string& method, std::string& path,
        qore_http_header_pairs_t& out, ExceptionSink* xsink);

//! The largest value of a \c Content-Length that an HTTP/3 client accepts (2^62 - 1, a QUIC variable-length integer)
static constexpr int64 QORE_HTTP_MAX_CONTENT_LENGTH = (static_cast<int64>(1) << 62) - 1;

//! Parses a \c Content-Length field value as the HTTP/2 and HTTP/3 clients do (nghttp2, nghttp3)
/** The value is decimal digits only, without whitespace, and at most @ref QORE_HTTP_MAX_CONTENT_LENGTH

    @return the length, or -1 if a client does not accept the value as a length
*/
DLLLOCAL inline int64 qore_http_parse_content_length(const char* value, size_t vlen) {
    if (!vlen) {
        return -1;
    }
    int64 v = 0;
    for (size_t i = 0; i < vlen; ++i) {
        if (value[i] < '0' || value[i] > '9') {
            return -1;
        }
        int64 d = value[i] - '0';
        if (v > (QORE_HTTP_MAX_CONTENT_LENGTH - d) / 10) {
            return -1;
        }
        v = v * 10 + d;
    }
    return v;
}

//! The body rules of an HTTP/2 or HTTP/3 server response, which the client's HTTP layer enforces (qore#7212)
/** A client treats a response that breaks them as malformed: with HTTP/3, the client's nghttp3 closes the whole
    connection with every other stream on it (a malformed message cannot be confined to its stream with nghttp3), so
    a server must never send one: with these rules, it refuses or corrects the response of a handler instead.

    - more than one \c Content-Length field, or one that is not a length as the clients parse it (digits only, at
      most @ref QORE_HTTP_MAX_CONTENT_LENGTH): refused;
    - a 204 response with a \c Content-Length other than \c "0": refused;
    - a response to HEAD, or with status 1xx, 204, or 304, has no content: a body given for it is not sent
      (a 2xx response to CONNECT carries tunnel payload in DATA frames and is not suppressed);
    - otherwise the content sent must have the declared length: a complete body of another length is refused, and a
      streamed body that turns out longer or shorter ends the stream with a reset (a stream error) instead of a
      normal end.

    Add the response's header fields with add(), then call check().
*/
class QoreHttpResponseBodyRule {
public:
    //! Returns true if an HTTP/2 or HTTP/3 server response has no DATA payload (HEAD, 1xx, 204, or 304)
    /** A 2xx response to CONNECT is not included: in HTTP/2 and HTTP/3 (RFC 9113 section 8.5, RFC 8441 section 5,
        RFC 9220 section 3), the tunnel payload travels in DATA frames on the CONNECT stream.
    */
    DLLLOCAL static bool serverResponseHasNoBody(int status, const char* method) {
        return (method && !qore_ascii_strcasecmp(method, "HEAD"))
            || (status >= 100 && status < 200)
            || status == 204
            || status == 304;
    }

    //! Returns true if an HTTP/1.x response with the given status to a request with the given method has no body
    /** Per RFC 9110 section 6.4.1 and RFC 9112 section 6.3 (rules 1 and 2):
        - any response to a HEAD request;
        - any 1xx (Informational), 204 (No Content), or 304 (Not Modified) response;
        - any 2xx (Successful) response to a CONNECT request (the connection becomes a tunnel after the header).
    */
    DLLLOCAL static bool responseHasNoBody(int status, const char* method) {
        return serverResponseHasNoBody(status, method)
            || (status >= 200 && status < 300 && method && !qore_ascii_strcasecmp(method, "CONNECT"));
    }

    //! Creates the object for an HTTP/2 or HTTP/3 server response with the given status and request method
    DLLLOCAL QoreHttpResponseBodyRule(int status, const char* method)
            : status(status), no_body(serverResponseHasNoBody(status, method)) {
    }

    //! Adds a header field; the name is compared case-insensitively
    DLLLOCAL void add(const char* name, size_t nlen, const char* value, size_t vlen) {
        if (nlen != 14 || qore_ascii_strncasecmp(name, "content-length", 14)) {
            return;
        }
        ++count;
        raw.assign(value, vlen);
        int64 v = qore_http_parse_content_length(value, vlen);
        if (v < 0) {
            invalid = raw;
            return;
        }
        content_length = v;
    }

    //! Returns an empty string if the response is valid, otherwise why it is not
    /** @param body_len the length of the complete body, or -1 for a body that is streamed
    */
    DLLLOCAL std::string check(int64 body_len) const {
        if (count > 1) {
            return "the response has " + std::to_string(count) + " content-length fields";
        }
        if (!invalid.empty() || (count && content_length < 0)) {
            return "the content-length of the response ('" + invalid + "') is not a valid length";
        }
        // a client accepts only "0" itself in a 204 response
        if (status == 204 && count && raw != "0") {
            return "a 204 response has a content-length of '" + raw + "', not '0'";
        }
        if (!no_body && count && body_len >= 0 && content_length != body_len) {
            return "the content-length of the response (" + std::to_string(content_length)
                + ") does not match the length of its body (" + std::to_string(body_len) + " bytes)";
        }
        return std::string();
    }

    //! Returns true if no content may be sent with the response (a response to HEAD, or with status 1xx, 204, or 304)
    DLLLOCAL bool noBody() const {
        return no_body;
    }

    //! Returns the length that a streamed body must have: 0 without content, the declared length, or -1
    DLLLOCAL int64 streamLength() const {
        return no_body ? 0 : (count == 1 ? content_length : -1);
    }

private:
    int status;
    bool no_body;
    int count = 0;
    int64 content_length = -1;
    //! the value of the last content-length field
    std::string raw;
    std::string invalid;
};

//! Returns the value of the first field with the given name, compared case-insensitively, or nullptr
DLLLOCAL inline const std::string* qore_find_http_header(const qore_http_header_pairs_t& headers,
        const char* name) {
    for (const auto& h : headers) {
        if (!qore_ascii_strcasecmp(h.first.c_str(), name)) {
            return &h.second;
        }
    }
    return nullptr;
}

//! A media-type parameter found in a \c Content-Type value
struct qore_http_media_type_param {
    //! the parameter value, with any quoted-string unquoted
    std::string value;
    //! the offset of the \c ';' that begins the parameter
    size_t begin = 0;
    //! the offset of the \c ';' that ends the parameter, or the length of the field value for the last parameter
    size_t end = 0;
};

//! Finds a media-type parameter in a \c Content-Type value (RFC 9110 sections 5.6.6 and 8.3.1)
/** Parameters follow the type and subtype, each after a \c ';'; parameter names are compared case-insensitively
    and only whole names match, so \c "xcharset" is not \c "charset".  A quoted-string value is unquoted, with
    quoted-pairs (\c "\\x") decoded, and a \c ';' inside it does not end the parameter.

    Whitespace around the \c '=' is accepted although RFC 9110 does not allow it, and a token value enclosed in
    single quotes is unwrapped, since some senders quote that way and a single quote is never part of a charset
    name.

    @param content_type the \c Content-Type field value; may be nullptr
    @param name the parameter name to find
    @param param the parameter found; set only if the return value is true

    @return true if the parameter was found; the first one is returned if the name occurs more than once
*/
DLLLOCAL bool qore_find_http_media_type_param(const char* content_type, const char* name,
        qore_http_media_type_param& param);

//! Returns the media type of a \c Content-Type value: the type and subtype, lower case, without parameters
DLLLOCAL inline std::string qore_http_media_type(const char* content_type) {
    if (!content_type) {
        return std::string();
    }
    std::string rv = content_type;
    size_t semicolon = rv.find(';');
    if (semicolon != std::string::npos) {
        rv.resize(semicolon);
    }
    while (!rv.empty() && qore_isspace(rv.back())) {
        rv.pop_back();
    }
    while (!rv.empty() && qore_isspace(rv.front())) {
        rv.erase(0, 1);
    }
    for (char& c : rv) {
        c = static_cast<char>(qore_ascii_tolower(c));
    }
    return rv;
}

#endif
