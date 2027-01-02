/*
    QoreHttpClientObject.cpp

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

/*
    RFC 2616 HTTP 1.1
    RFC 2617 HTTP authentication
    RFC 3986 HTTP URI specification
*/

#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/QoreURL.h>
#include <qore/QoreHttpClientObject.h>
#include <qore/HttpClientConnectionManager.h>
#include <qore/QoreFuture.h>
#include <qore/AsyncCompletionAction.h>
#include "qore/intern/QoreHttp2ClientConnection.h"
#include "qore/intern/QoreChannel.h"
#include "qore/intern/QoreEventNotifier.h"
#include "qore/intern/QC_EventNotifier.h"
#include "qore/intern/QC_Future.h"
#include "qore/intern/QC_FutureImpl.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/QoreHttp1ClientConnection.h"
#include "qore/intern/QoreHttp3ClientConnection.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/QoreTlsExporter.h"
#include "qore/intern/ql_misc.h"
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QC_Queue.h"
#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QoreHttpClientObjectIntern.h"
#include "qore/intern/qore_encoding_private.h"
#include "qore/intern/QoreHttpBodyCharset.h"
#include "qore/intern/QoreHttpHeaderPairs.h"
#include "qore/intern/QoreHttpHeaderTokens.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/ql_crypto.h"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include "qore/intern/QoreOpenSSLErrorScope.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/ql_compression.h"

#include "qore/intern/qore_socket_private.h"
#include "qore/intern/qore_string_private.h"

#include "qore/intern/Http2Session.h"
#include "qore/intern/QuicSession.h"

#include "qore/intern/QuicCommon.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/QoreUriReference.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/CompressionTransforms.h"
#include "qore/intern/SseEventFramer.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/HttpClientDrainDebug.h"
#include "qore/intern/QoreHttpManagerSysEnvOps.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_url_authority.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreSandboxMemory.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <map>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <cinttypes>

// issue #3564: set the I/O timeout for reading an incoming HTTP header after an aborted outbound chunked transfer
static const int ABORTED_TIMEOUT_MS = 5000;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<method_map_t> method_map_storage;
method_map_t& method_map = method_map_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<strcase_set_t> header_ignore_storage;
strcase_set_t& header_ignore = header_ignore_storage.value;

static const QoreStringNode* get_string_header_node(ExceptionSink* xsink, QoreHashNode& h, const char* header,
        bool allow_multiple = false) {
    QoreValue n = h.getKeyValue(header);
    if (n.isNothing())
        return nullptr;

    qore_type_t t = n.getType();
    if (t == NT_STRING) {
        QoreStringNodeValueHelper str(n);
        QoreStringNode* rv = str.getReferencedValue();
        h.setKeyValue(header, rv, xsink);
        return (xsink && *xsink) ? nullptr : rv;
    }
    assert(t == NT_LIST);
    if (!allow_multiple) {
        xsink->raiseException("HTTP-HEADER-ERROR", "multiple \"%s\" headers received in HTTP message", header);
        return nullptr;
    }
    // convert list to a comma-separated string
    const QoreListNode* l = n.get<const QoreListNode>();
    // get first list entry
    n = l->retrieveEntry(0);
    assert(n.getType() == NT_STRING);
    QoreStringNodeValueHelper first(n);
    QoreStringNode* rv = new QoreStringNode(**first);
    for (size_t i = 1; i < l->size(); ++i) {
        n = l->retrieveEntry(i);
        assert(n.getType() == NT_STRING);
        rv->concat(',');
        QoreStringValueHelper str(n);
        qore_string_private::get(rv)->concat(*str);
    }
    // dereference old list and save reference to return value in header hash
    h.setKeyValue(header, rv, xsink);
    return rv;
}

static const char* get_string_header(ExceptionSink* xsink, QoreHashNode& h, const char* header,
        bool allow_multiple = false) {
   const QoreStringNode* str = get_string_header_node(xsink, h, header, allow_multiple);
   return str && !str->empty() ? str->c_str() : nullptr;
}

// Reads a normalized string header without mutating the header hash.  Use this
// after response headers may have been exposed through info/callback hashes.
static QoreStringNode* get_string_header_node_ref(ExceptionSink* xsink, const QoreHashNode& h, const char* header,
        bool allow_multiple = false) {
    QoreValue n = h.getKeyValue(header);
    if (n.isNothing())
        return nullptr;

    qore_type_t t = n.getType();
    if (t == NT_STRING) {
        QoreStringNodeValueHelper str(n);
        return str.getReferencedValue();
    }
    assert(t == NT_LIST);
    if (!allow_multiple) {
        xsink->raiseException("HTTP-HEADER-ERROR", "multiple \"%s\" headers received in HTTP message", header);
        return nullptr;
    }

    const QoreListNode* l = n.get<const QoreListNode>();
    n = l->retrieveEntry(0);
    assert(n.getType() == NT_STRING);
    QoreStringNodeValueHelper first(n);
    QoreStringNode* rv = new QoreStringNode(**first);
    for (size_t i = 1; i < l->size(); ++i) {
        n = l->retrieveEntry(i);
        assert(n.getType() == NT_STRING);
        rv->concat(',');
        QoreStringValueHelper str(n);
        qore_string_private::get(rv)->concat(*str);
    }
    return rv;
}

static std::optional<std::string> get_string_header_value(ExceptionSink* xsink, const QoreHashNode& h,
        const char* header, bool allow_multiple = false) {
    SimpleRefHolder<QoreStringNode> str(get_string_header_node_ref(xsink, h, header, allow_multiple));
    if ((xsink && *xsink) || !str || str->empty()) {
        return std::nullopt;
    }
    return std::string(str->c_str());
}

const char* qore_http_client_object_ops::getHttpStatusMessage(int code) {
    switch (code) {
        // 1xx: Informational
        case 100: return "Continue";
        case 101: return "Switching Protocols";
        case 102: return "Processing";
        // 2xx: Success
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 203: return "Non-Authoritative Information";
        case 204: return "No Content";
        case 205: return "Reset Content";
        case 206: return "Partial Content";
        case 207: return "Multi-Status";
        case 208: return "Already Reported";
        case 226: return "IM Used";
        // 3xx: Redirection
        case 300: return "Multiple Choices";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 303: return "See Other";
        case 304: return "Not Modified";
        case 305: return "Use Proxy";
        case 307: return "Temporary Redirect";
        case 308: return "Permanent Redirect";
        // 4xx: Client Errors
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 402: return "Payment Required";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 406: return "Not Acceptable";
        case 407: return "Proxy Authentication Required";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 410: return "Gone";
        case 411: return "Length Required";
        case 412: return "Precondition Failed";
        case 413: return "Request Entity Too Large";
        case 414: return "Request-URI Too Long";
        case 415: return "Unsupported Media Type";
        case 416: return "Requested Range Not Satisfiable";
        case 417: return "Expectation Failed";
        case 418: return "I'm a teapot";
        case 420: return "Enhance Your Calm";
        case 422: return "Unprocessable Entity";
        case 423: return "Locked";
        case 424: return "Failed Dependency";
        case 425: return "Unordered Collection";
        case 426: return "Upgrade Required";
        case 428: return "Precondition Required";
        case 429: return "Too Many Requests";
        case 431: return "Request Header Fields Too Large";
        // 5xx: Server Errors
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        case 505: return "HTTP Version Not Supported";
        case 509: return "Bandwidth Limit Exceeded";
        case 510: return "Not Extended";
        case 511: return "Network Authentication Required";
    }
    return "Unknown";
}

// returns true if a Content-Type value declares its own charset or is a multipart type with a boundary, so no
// charset parameter may be added to it
static bool qore_http_content_type_has_charset(const char* content_type) {
    qore_http_media_type_param param;
    return qore_find_http_media_type_param(content_type, "charset", param)
        || qore_find_http_media_type_param(content_type, "boundary", param);
}

// sets the "charset" info key from the charset parameter of a Content-Type value, if it has one
static void set_charset_info(ExceptionSink* xsink, const char* content_type, QoreHashNode& info) {
    qore_http_media_type_param charset;
    if (qore_find_http_media_type_param(content_type, "charset", charset) && !charset.value.empty()) {
        info.setKeyValue("charset", new QoreStringNode(charset.value.c_str()), xsink);
    }
}

static void set_body_content_type_info(ExceptionSink* xsink, QoreHashNode& headers, QoreHashNode& info) {
    SimpleRefHolder<QoreStringNode> ct(get_string_header_node_ref(xsink, headers, "content-type", true));
    if (*xsink || !ct || ct->empty()) {
        return;
    }

    const char* start = ct->c_str();
    while (*start == ' ') {
        ++start;
    }
    const char* end = start;
    while (*end && *end != ';' && *end != ',') {
        ++end;
    }
    QoreStringNode* base_ct = new QoreStringNode();
    if (end > start) {
        base_ct->concat(start, end - start);
    }
    base_ct->trim();
    if (!base_ct->empty()) {
        info.setKeyValue("body-content-type", base_ct, xsink);
    } else {
        base_ct->deref(xsink);
    }

    // processContentType() saves the value before it strips the charset parameter; before it runs, the
    // header still has it
    QoreValue orig = headers.getKeyValue("_qore_orig_content_type");
    if (orig.getType() != NT_STRING) {
        orig = headers.getKeyValue("content-type");
        if (orig.getType() != NT_STRING) {
            return;
        }
    }

    QoreStringValueHelper orig_str_helper(orig);
    set_charset_info(xsink, orig_str_helper->c_str(), info);
}

static qore_uncompress_to_string_max_t get_decoder_for_content_encoding(const char* content_encoding,
        bool& ignore_encoding) {
    ignore_encoding = false;
    if (!content_encoding) {
        return nullptr;
    }

    const char* start = content_encoding;
    while (*start == ' ' || *start == '\t') {
        ++start;
    }
    const char* end = start;
    while (*end && *end != ',' && *end != ';' && *end != ' ') {
        ++end;
    }
    if (end <= start) {
        return nullptr;
    }

    QoreString token;
    token.concat(start, end - start);
    const char* tok = token.c_str();

    if (!qore_ascii_strcasecmp(tok, "identity")) {
        ignore_encoding = true;
        return nullptr;
    }

    if (!qore_ascii_strcasecmp(tok, "deflate") || !qore_ascii_strcasecmp(tok, "x-deflate")) {
        return qore_inflate_to_string;
    }
    if (!qore_ascii_strcasecmp(tok, "gzip") || !qore_ascii_strcasecmp(tok, "x-gzip")) {
        return qore_gunzip_to_string;
    }
    if (!qore_ascii_strcasecmp(tok, "bzip2") || !qore_ascii_strcasecmp(tok, "x-bzip2")) {
        return qore_bunzip2_to_string;
    }
    if (!qore_ascii_strcasecmp(tok, "br")) {
        return qore_unbrotli_to_string;
    }
    if (!qore_ascii_strcasecmp(tok, "zstd")) {
        return qore_unzstd_to_string;
    }

    return nullptr;
}

//! Returns a binary decompressor for the given content-encoding, or nullptr if none needed.
/** Used by the HTTP/2 and HTTP/3 binary response paths where the body stays as BinaryNode.
    @param content_encoding the Content-Encoding header value (must not be nullptr)
    @param xsink for raising exceptions on unknown encodings
    @return the decompressor function, or nullptr for identity/character encodings
*/
static qore_uncompress_to_binary_max_t get_binary_decoder_for_content_encoding(const char* content_encoding,
        ExceptionSink* xsink) {
    if (!qore_ascii_strcasecmp(content_encoding, "deflate") || !qore_ascii_strcasecmp(content_encoding, "x-deflate")) {
        return qore_inflate_to_binary;
    }
    if (!qore_ascii_strcasecmp(content_encoding, "gzip") || !qore_ascii_strcasecmp(content_encoding, "x-gzip")) {
        return qore_gunzip_to_binary;
    }
    if (!qore_ascii_strcasecmp(content_encoding, "bzip2") || !qore_ascii_strcasecmp(content_encoding, "x-bzip2")) {
        return qore_bunzip2_to_binary;
    }
    if (!qore_ascii_strcasecmp(content_encoding, "br")) {
        return qore_unbrotli_to_binary;
    }
    if (!qore_ascii_strcasecmp(content_encoding, "zstd")) {
        return qore_unzstd_to_binary;
    }
    if (!qore_ascii_strcasecmp(content_encoding, "identity")) {
        return nullptr;
    }
    xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
        "don't know how to handle content-encoding '%s'", content_encoding);
    return nullptr;
}

//! Converts a DECOMPRESSION-LIMIT-EXCEEDED exception into HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE
/** @param max_size the maximum response body size
    @param xsink the exception sink to check
*/
static void convert_response_body_limit_error(int64 max_size, ExceptionSink* xsink) {
    if (!*xsink) {
        return;
    }
    // the error code can be an inline short string, which has no node (issue #7038)
    if (QoreStringDataHelper(xsink->getExceptionErr()) != "DECOMPRESSION-LIMIT-EXCEEDED") {
        return;
    }
    xsink->clear();
    xsink->raiseException("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", "the decoded response body exceeds the maximum "
        "response body size of %lld bytes", (long long)max_size);
}

//! Returns the message body of a response that arrived as binary, decoded according to its content encoding
/** The connection decides how a body is delivered from its media type: a text type arrives as a string, and
    any other type as binary, whose octets are not text.  A body that carries a content encoding always arrives
    as binary, because the compressed octets are not the body; decoding it restores the type the media type
    calls for, and text is decoded by the rules shared by all HTTP clients (see qore_get_http_body_charset()),
    which also examine the decoded data.

    @param bin the body as received
    @param content_type the \c Content-Type of the response, if any
    @param assumed the encoding assumed for text whose encoding is not determined otherwise
    @param content_encoding the content encoding to decode, or nullptr if the body is not encoded
    @param encoding_passthru true if an encoded body is returned encoded
    @param max_size the maximum size in bytes of the decoded body; 0 = no limit
    @param xsink exception sink; a decoded body that exceeds @p max_size raises
    \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE

    @return the body, or no value if there is nothing to change
*/
static QoreValue process_binary_body(const BinaryNode* bin, const char* content_type, const QoreEncoding* assumed,
        const char* content_encoding, bool encoding_passthru, int64 max_size, ExceptionSink* xsink) {
    if (!bin || !bin->size()) {
        return QoreValue();
    }

    if (content_encoding) {
        if (encoding_passthru) {
            return bin->refSelf();
        }
        // the first coding of the header is decoded, as with a body that is decoded as it is received
        const char* start = content_encoding;
        while (*start == ' ' || *start == '\t') {
            ++start;
        }
        const char* end = start;
        while (*end && *end != ',' && *end != ';' && *end != ' ') {
            ++end;
        }
        std::string token(start, end - start);
        qore_uncompress_to_binary_max_t bin_dec = token.empty()
            ? nullptr : get_binary_decoder_for_content_encoding(token.c_str(), xsink);
        if (*xsink) {
            return QoreValue();
        }
        // an encoding that is not a compression, such as "identity", leaves the body as it is
        if (bin_dec) {
            SimpleRefHolder<BinaryNode> decoded(bin_dec(bin, max_size, xsink));
            convert_response_body_limit_error(max_size, xsink);
            if (*xsink || !decoded) {
                return QoreValue();
            }
            return qore_decode_http_response_body(content_type, *decoded, assumed, xsink);
        }
    }

    return qore_decode_http_response_body(content_type, bin, assumed, xsink);
}

//! Decodes the content coding of a response body that is delivered as it is received
/** A body that is written to an output stream or passed to a receive callback in chunks is decompressed chunk by
    chunk, so it can be delivered decoded without holding it in memory; the decoded data is passed on one output buffer
    of the decompressor at a time, so a small chunk that decompresses to a large amount of data is never held in memory
    either.  The content coding is determined by the rules used for a body that is received whole (see
    normalizeContentEncoding()): only the first coding is decoded, and a character encoding sent as the content coding,
    \c "identity", and an unknown coding (issue #2953) leave the body as it is received.
*/
class StreamedBodyDecoder {
public:
    //! Receives decoded data; returns 0 for OK, -1 if an exception was raised
    typedef std::function<int(const char* data, size_t len)> sink_t;

    //! Sets up decoding for the given \c Content-Encoding header value
    /** @param content_encoding the \c Content-Encoding value of the response, if any
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int init(const std::string& content_encoding, ExceptionSink* xsink) {
        transform = nullptr;
        bool ignore_encoding = false;
        if (content_encoding.empty() || !get_decoder_for_content_encoding(content_encoding.c_str(),
                ignore_encoding)) {
            return 0;
        }
        const char* start = content_encoding.c_str();
        while (*start == ' ' || *start == '\t') {
            ++start;
        }
        const char* end = start;
        while (*end && *end != ',' && *end != ';' && *end != ' ') {
            ++end;
        }
        std::string token(start, end - start);
        SimpleRefHolder<QoreStringNode> alg(new QoreStringNode(
            CompressionTransforms::getContentCodingAlgorithm(token.c_str())));
        transform = CompressionTransforms::getDecompressor(*alg, 0, xsink);
        if (*xsink) {
            transform = nullptr;
            return -1;
        }
        buf_size = transform->outputBufferSize();
        if (!buf_size) {
            buf_size = 4096;
        }
        buf.reset(new char[buf_size]);
        return 0;
    }

    //! Returns true if the body is decoded
    DLLLOCAL bool active() const {
        return (bool)transform;
    }

    //! Decodes a body chunk as received; the body must be decoded
    /** @param body_val the body chunk as received
        @param sink receives the decoded data
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int decode(QoreValue body_val, const sink_t& sink, ExceptionSink* xsink) {
        assert(transform);
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* bin = body_val.get<const BinaryNode>();
            return apply(static_cast<const char*>(bin->getPtr()), bin->size(), sink, xsink);
        }
        QoreStringValueHelper str(body_val);
        return apply(str->c_str(), str->size(), sink, xsink);
    }

    //! Passes the decoded data held by the decompressor at the end of the body to the sink
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int finish(const sink_t& sink, ExceptionSink* xsink) {
        if (!transform) {
            return 0;
        }
        return apply(nullptr, 0, sink, xsink);
    }

    //! Writes a body chunk as received to the output stream, decoded if the body is decoded
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int write(OutputStream* os, QoreValue body_val, ExceptionSink* xsink) {
        if (transform) {
            return decode(body_val, getStreamSink(os, xsink), xsink);
        }
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* bin = body_val.get<const BinaryNode>();
            if (bin->size()) {
                os->write(bin->getPtr(), bin->size(), xsink);
            }
        } else if (body_val.getType() == NT_STRING) {
            QoreStringValueHelper str(body_val);
            if (str->size()) {
                os->write(str->c_str(), str->size(), xsink);
            }
        }
        return *xsink ? -1 : 0;
    }

    //! Writes the decoded data held by the decompressor at the end of the body to the output stream
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int finish(OutputStream* os, ExceptionSink* xsink) {
        return finish(getStreamSink(os, xsink), xsink);
    }

private:
    SimpleRefHolder<Transform> transform;
    std::unique_ptr<char[]> buf;
    size_t buf_size = 0;

    //! Returns a sink that writes to the output stream
    DLLLOCAL static sink_t getStreamSink(OutputStream* os, ExceptionSink* xsink) {
        return [os, xsink] (const char* data, size_t len) -> int {
            os->write(data, len, xsink);
            return *xsink ? -1 : 0;
        };
    }

    //! Passes input through the decompressor; with no input, flushes the decompressor
    DLLLOCAL int apply(const char* src, size_t len, const sink_t& sink, ExceptionSink* xsink) {
        int64 remaining = static_cast<int64>(len);
        if (src && !remaining) {
            return 0;
        }
        // a small input can decompress to many output buffers, each of which is passed to the sink
        for (unsigned iteration = 1; ; ++iteration) {
            if (!(iteration % 10) && qore_check_cancel(xsink, "HTTP response body decoding")) {
                return -1;
            }
            std::pair<int64, int64> r = transform->apply(src, remaining, buf.get(), buf_size, xsink);
            if (*xsink) {
                return -1;
            }
            if (r.second && sink(buf.get(), r.second)) {
                return -1;
            }
            if (!src) {
                // flushing: the decompressor is drained once it produces no more output
                if (!r.second) {
                    break;
                }
                continue;
            }
            src += r.first;
            remaining -= r.first;
            // once all input is consumed, a full output buffer means that the decompressor can hold more output for
            // the input given; it is drained with empty input, so no output is held back until the next chunk
            if (!remaining && r.second < static_cast<int64>(buf_size)) {
                break;
            }
        }
        return 0;
    }
};

// ============================================================================
// REDIRECT CHAIN HELPERS
// ----------------------------------------------------------------------------
// Shared by the blocking send path (send_internal_conn_mgr) and the
// non-blocking poll operation (HttpClientConnMgrPollOp), so that both APIs
// follow the same redirects to the same targets with the same request
// changes and report the same metadata.
// ============================================================================

// RFC 9110 section 15.4: the redirect status codes that are followed automatically; 300 (no single target), 304
// (not a redirect), 305 (deprecated for security reasons), and 306 (unused) are returned to the caller
static bool is_followed_redirect_status(int code) {
    return code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
}

// returns true if a send of a part of a request body failed because the stream or the connection has ended, so that no
// more of the body can be sent and the result of the request is what has been received for it (qore#9919)
/* response_complete: returns true if the whole response is there already: any failure to send the rest of the body to
   the server ends the sending only then
*/
template <typename F>
static bool is_send_end_error(const HttpClientConnectionBase* conn, ExceptionSink* xsink, F&& response_complete) {
    // the rest of an HTTP/1.1 request body is sent also after a 101 response, which does not end it; the connection's
    // operation handles a response that comes before the end of the body
    HttpClientProtocol protocol = conn->getProtocol();
    if (protocol != HttpClientProtocol::H2 && protocol != HttpClientProtocol::H3) {
        return false;
    }
    // the error code can be an inline short string, which has no node
    QoreStringDataHelper err(xsink->getExceptionErr());
    if (err == "HTTP2-STREAM-CLOSED" || err == "HTTP2-STREAM-RESET" || err == "HTTP2-STREAM-REFUSED"
            || err == "HTTP2-CONNECTION-CLOSED" || err == "QUIC-STREAM-CLOSED" || err == "QUIC-STREAM-RESET"
            || (err == "HTTPCLIENT-STATE-ERROR" && conn->isClosed())) {
        return true;
    }
    // a server that takes no more of the body (it stopped reading or grants no flow-control credit), or a write on a
    // connection that the server has closed
    if (err == "HTTPCLIENT-STATE-ERROR" || err == "QUIC-ERROR" || err == "HTTP2-FLOW-CONTROL"
            || err == "HTTP3-FLOW-CONTROL" || err == "SOCKET-CLOSED" || err == "SOCKET-SEND-ERROR"
            || err == "SOCKET-SSL-ERROR") {
        return response_complete();
    }
    // the general error is taken only for a session that has ended with its connection
    return err == "HTTP2-ERROR" && QoreStringDataHelper(xsink->getExceptionDesc()) == "no HTTP/2 session active"
        && response_complete();
}

// returns a URL or request target for an error message with every value of its query and fragment parameters
// replaced by "<masked>": a parameter value ends at the next '&', ';' or '#', an empty value is kept, and a
// parameter without a '=' is replaced as a whole; the query can carry credentials (an access token, an OAuth code,
// the signature of a presigned URL), and the library has no list of the parameter names that are sensitive, so every
// value is masked (qore#9001); the result is valid in the default encoding as qore_msg_text() gives it, as a URL
// (a redirect location) can have bytes that are not (qore#9064)
static std::string mask_url_query_values(const std::string& url) {
    size_t pos = url.find_first_of("?#");
    if (pos == std::string::npos) {
        return qore_msg_text(url.c_str());
    }
    std::string rv(url, 0, pos);
    while (pos < url.size()) {
        // the separator that starts the parameter
        rv += url[pos++];
        size_t end = url.find_first_of("&;#", pos);
        if (end == std::string::npos) {
            end = url.size();
        }
        if (end > pos) {
            size_t eq = url.find('=', pos);
            if (eq != std::string::npos && eq < end) {
                rv.append(url, pos, eq + 1 - pos);
                if (end > eq + 1) {
                    rv += "<masked>";
                }
            } else {
                rv += "<masked>";
            }
        }
        pos = end;
    }
    return qore_msg_text(rv.c_str());
}

// returns true if the octet of a request target must be percent-encoded: every octet that is not a printable ASCII
// character (a control character, the space, which would end the request target in the request line (qore#9089), DEL
// and every octet >= 0x80), the characters that RFC 3986 does not allow in a URI ("<>\\^`{|}), "#", as a request
// target cannot carry a fragment, and "[" and "]", which are only allowed in the host of a URI; this is the set that
// HttpClientIo's encode_http_request_target() refuses with pre_encoded = True, plus "[" and "]" (qore#9098)
static bool pre_encoded_target_octet_must_be_encoded(unsigned char c) {
    if (c <= 0x20 || c >= 0x7f) {
        return true;
    }
    switch (c) {
        case '"':
        case '#':
        case '<':
        case '>':
        case '[':
        case '\\':
        case ']':
        case '^':
        case '`':
        case '{':
        case '|':
        case '}':
            return true;
        default:
            return false;
    }
}

// returns true if the octet is an ASCII hex digit
static bool is_ascii_hex_digit(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// checks a request target that the caller has percent-encoded (the pre_encoded_urls option): raises
// URL-ENCODING-ERROR and returns -1 if it has an octet that must be percent-encoded or a "%" that does not start a
// percent-encoded octet, else returns 0; the target is reported with its query values masked (qore#9001) and the
// octet as an unsigned value with its offset (qore#9098)
static int check_pre_encoded_request_target(ExceptionSink* xsink, const char* target) {
    const unsigned char* start = reinterpret_cast<const unsigned char*>(target);
    size_t cancel_check = 0;
    for (const unsigned char* p = start; *p; ++p) {
        if (++cancel_check % 100 == 0 && qore_check_cancel(xsink, "HTTP request path check")) {
            return -1;
        }
        size_t offset = p - start;
        if (*p == '%') {
            // the string is NUL-terminated, so the second test is only made if the first octet is a hex digit
            if (is_ascii_hex_digit(p[1]) && is_ascii_hex_digit(p[2])) {
                p += 2;
                continue;
            }
            xsink->raiseException("URL-ENCODING-ERROR", "URI path '%s' contains a '%%' at offset %zu that is not "
                "followed by two hex digits, when the 'pre_encoded_urls' option is set, URLs must be already encoded "
                "with percent encoding", mask_url_query_values(target).c_str(), offset);
            return -1;
        }
        if (pre_encoded_target_octet_must_be_encoded(*p)) {
            xsink->raiseException("URL-ENCODING-ERROR", "URI path '%s' contains an unencoded character ('%%%02X') at "
                "offset %zu, when the 'pre_encoded_urls' option is set, URLs must be already encoded with percent "
                "encoding", mask_url_query_values(target).c_str(), static_cast<unsigned>(*p), offset);
            return -1;
        }
    }
    return 0;
}

// returns true if both connections address the same origin (RFC 6454: scheme, host, and port)
static bool is_same_origin(const con_info& a, const con_info& b) {
    if (a.ssl != b.ssl || a.is_unix != b.is_unix || a.port != b.port) {
        return false;
    }
    // a UNIX domain socket is identified by its filesystem path, which is case-sensitive
    return a.is_unix ? a.host == b.host : !qore_ascii_strcasecmp(a.host.c_str(), b.host.c_str());
}

// returns true if the TLS settings of a client's connection manager are bound to the origin of its requests: an
// opt-out of the verification of the server (accept_all_certs, or a verification mode set without SSL_VERIFY_PEER),
// a pinned server certificate or, unless kept, a client certificate or key; a redirect to another origin then needs
// a manager of its own (qore#9201)
static bool tls_options_bound_to_origin(const HttpClientConnectionManagerBase::Options& opts,
        bool keep_client_credentials) {
    return opts.accept_all_certs
        || (opts.ssl_verify_mode != QORE_SSL_VERIFY_MODE_UNSET && !(opts.ssl_verify_mode & SSL_VERIFY_PEER))
        || !opts.ssl_pinned_cert_der.empty()
        || (!keep_client_credentials && (opts.client_cert || opts.client_key));
}

// sets the TLS settings of the connections that a redirect makes to another origin than that of the original
// request from the settings of the client's connection manager: the server is verified (SSL_VERIFY_PEER is set
// explicitly, so that neither an opt-out of the client nor the process-wide TLS verification mode, which can be
// TlsVerifyMode::Tolerant, turns verification off), with the default CAs or the CA settings of the client (CA file
// and path, trust store), the certificate pinned for the original origin does not apply, and no client certificate
// or key is presented unless kept (qore#9201)
static void set_cross_origin_tls_options(HttpClientConnectionManagerBase::Options& opts,
        bool keep_client_credentials) {
    opts.accept_all_certs = false;
    opts.ssl_verify_mode = (opts.ssl_verify_mode == QORE_SSL_VERIFY_MODE_UNSET ? 0 : opts.ssl_verify_mode)
        | SSL_VERIFY_PEER;
    opts.ssl_pinned_cert_der.clear();
    if (!keep_client_credentials) {
        opts.client_cert = nullptr;
        opts.client_key = nullptr;
    }
}

// returns the origin of a connection as an absolute URL prefix with no user information and no path
static std::string get_origin_url(const con_info& c, bool for_msg = false) {
    std::string rv = c.ssl ? "https://" : "http://";
    if (c.is_unix) {
        rv += "socket=";
        rv += c.unix_urlencoded_path;
        return rv;
    }
    int default_port = c.ssl ? 443 : 80;
    if (for_msg && (qore_msg_host_masked(c.host) || c.msg_origin_hidden())) {
        // a host that can hold credentials is masked in a message, as connection errors mask it (qore#8827), and so
        // is the host of a URL whose text get_masked_url() hides more of than its password, as the host can be that
        // text (ex: the host "PW" of "http://u/v@PW:80/p"; qore#9640)
        rv += "<masked>";
        if (c.port && c.port != default_port) {
            rv += ':';
            rv += std::to_string(c.port);
        }
    } else {
        // an IPv6 address literal must be enclosed in brackets (RFC 3986 section 3.2.2), with its zone after the RFC
        // 6874 delimiter "%25", also for an IPv6 host in brackets (qore#8789); the default port is left out, except
        // after a host with a ':', such as one that the compatibility reading took from user information, which
        // would be read back as a host and a port (ex: "http://u:1234/" for the host "u:1234"; qore#9640)
        q_url_append_host_port(rv, c.host.c_str(), c.host.size(), c.port, default_port);
    }
    return rv;
}

// returns the request target as it is sent (qore_http_request_target(), qore#9089), for a reported request line
static const char* get_reported_request_target(const char* method, const char* target, std::string& buf) {
    QoreHttpTargetForm form;
    const char* rv = qore_http_request_target(method, target, buf, form);
    return *rv ? rv : "/";
}

// returns the absolute-form request target that the HTTP/1 client sends through a plain HTTP proxy, as
// Http1ClientPollOperationPriv::submitRequest() makes it: the origin with no default port (for a UNIX socket URL, the
// encoded path of the socket), then the target in origin-form, or the origin alone for the asterisk-form of OPTIONS
// (RFC 9112 sections 3.2.2 and 3.2.4)
static std::string get_plain_proxy_request_target(const con_info& c, const char* method, const char* target) {
    std::string buf;
    QoreHttpTargetForm form;
    const char* t = qore_http_request_target(method, target, buf, form);
    std::string rv = "http://";
    if (c.is_unix) {
        rv += c.unix_urlencoded_path;
    } else {
        rv += (!c.port || c.port == 80) ? qore_url_host(c.host) : qore_url_authority(c.host, c.port);
    }
    if (form != QoreHttpTargetForm::Asterisk) {
        rv += *t ? t : "/";
    }
    return rv;
}

// returns the absolute URL of a request target on a connection, with no user information; the asterisk-form of an
// OPTIONS request names the origin alone (RFC 9112 section 3.2.4); for a message (\a for_msg), a host that can hold
// credentials is masked (qore#8827), and so is the target after it, which the text of the user information can go on
// into (ex: the path "/SECRET@host" of "http://u:x:8080/SECRET@host", whose host is "u:x"), and the target of a URL
// whose text get_masked_url() hides more of than its password (ex: the path "/PW@host" of "http:///user:8080/PW@host",
// whose host is "/user"; qore#9640)
static std::string get_request_url(const con_info& c, const std::string& target, const char* method = nullptr,
        bool for_msg = false) {
    std::string rv = get_origin_url(c, for_msg);
    if (method && !strcmp(method, "OPTIONS") && target == "*") {
        return rv;
    }
    if (for_msg && ((!c.is_unix && qore_msg_host_masked(c.host)) || c.msg_origin_hidden() || c.msg_target_masked
            || con_info::target_hides_more(target))) {
        rv += "/<masked>";
        return rv;
    }
    if (target.empty() || target[0] != '/') {
        rv += '/';
    }
    rv += target;
    return rv;
}

// returns the absolute URL of a request target on a connection for a message: with the values of its query masked
// (qore#9001), and with a host that can hold credentials masked (qore#8827)
static std::string get_request_url_msg(const con_info& c, const std::string& target, const char* method = nullptr) {
    return mask_url_query_values(get_request_url(c, target, method, true));
}

// returns the ASCII lower-case form of an HTTP header name (locale-independent per RFC 9110)
static std::string lower_header_name(const char* name, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c));
    }
    return out;
}

// the single definition of the request header names that carry credentials, in lower case; used for the
// redaction of diagnostics and connection information (Qore::HttpCredentialHeaders) and to bind credentials to the
// origin of a request on redirects
static const char* const http_credential_headers[] = {
    "authorization",
    "proxy-authorization",
    "cookie",
    "set-cookie",
    "x-api-key",
    "api-key",
    "apikey",
    "x-auth-token",
    "x-amz-security-token",
    "unstructured-api-key",
    "ocp-apim-subscription-key",
    "x-key",
};

// a header name containing any of these lower-case strings carries credentials; this is the case-insensitive
// regular expression QORE_HTTP_CREDENTIAL_HEADER_PATTERN: "api-?key" is "api-key" or "apikey"
static const char* const http_credential_header_substrings[] = {
    "token",
    "secret",
    "api-key",
    "apikey",
    "password",
    "auth",
};

const char* QORE_HTTP_CREDENTIAL_HEADER_PATTERN = "token|secret|api-?key|password|auth";

//! An immutable set of the lower-case names of additional sensitive headers, shared by the requests that use it
/** A declaration replaces the set of the client with a new one, so a request takes the names that apply when it
    starts by copying the pointer, not the set
*/
typedef std::shared_ptr<const std::set<std::string>> http_sensitive_header_set_t;

// returns the ASCII lower-case form of a character of an HTTP header name (locale-independent per RFC 9110)
static inline char lower_header_char(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

// returns true if the header name equals the lower-case string without regard to ASCII case
static bool header_name_equals(const char* name, size_t len, const char* lname) {
    size_t i = 0;
    for (; i < len; ++i) {
        if (!lname[i] || lower_header_char(name[i]) != lname[i]) {
            return false;
        }
    }
    return !lname[i];
}

// returns true if the header name contains the lower-case string without regard to ASCII case
static bool header_name_contains(const char* name, size_t len, const char* lsub) {
    size_t sublen = strlen(lsub);
    if (sublen > len) {
        return false;
    }
    for (size_t start = 0, end = len - sublen; start <= end; ++start) {
        size_t i = 0;
        while (i < sublen && lower_header_char(name[start + i]) == lsub[i]) {
            ++i;
        }
        if (i == sublen) {
            return true;
        }
    }
    return false;
}

// returns true if the header name carries credentials; the name is compared without regard to ASCII case and is not
// copied, as this is checked for every header of every request
static bool is_credential_header_name(const char* name, size_t len) {
    for (const char* h : http_credential_headers) {
        if (header_name_equals(name, len, h)) {
            return true;
        }
    }
    for (const char* sub : http_credential_header_substrings) {
        if (header_name_contains(name, len, sub)) {
            return true;
        }
    }
    return false;
}

// returns true if the header name is bound to the origin of a request: Host, which names it, and every credential
// header except Proxy-Authorization, which authenticates the proxy rather than the origin (RFC 9110 section 11.7.2),
// plus the names in the given set of additional lower-case names declared sensitive; the name is lower-cased in a
// copy only to look it up in a non-empty set of declared names
static bool is_origin_bound_name(const char* name, size_t len, const std::set<std::string>* extra) {
    if (header_name_equals(name, len, "host")) {
        return true;
    }
    if (header_name_equals(name, len, "proxy-authorization")) {
        return false;
    }
    if (is_credential_header_name(name, len)) {
        return true;
    }
    return extra && !extra->empty() && extra->find(lower_header_name(name, len)) != extra->end();
}

// the request headers that name or authenticate the origin of the original request; they are sent only to that
// origin, so a redirect can never forward credentials or a Host override to another server
static bool is_origin_bound_header(const char* name, const std::set<std::string>* extra = nullptr) {
    return is_origin_bound_name(name, strlen(name), extra);
}

bool qore_http_is_credential_header(const char* name, size_t len) {
    return is_credential_header_name(name, len);
}

bool qore_http_is_origin_bound_header(const char* name, size_t len) {
    return is_origin_bound_name(name, len, nullptr);
}

QoreHashNode* qore_http_get_credential_headers() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), nullptr);
    for (const char* h : http_credential_headers) {
        rv->setKeyValue(h, true, nullptr);
    }
    return rv.release();
}

// the request headers that describe request content; removed when a redirect turns the request into one without
// a body (RFC 9110 section 15.4)
static bool is_content_header(const char* name) {
    return !qore_ascii_strncasecmp(name, "content-", 8) || !qore_ascii_strcasecmp(name, "transfer-encoding");
}

// removes all headers matching the given predicate from a request header hash
template <typename Pred>
static void remove_request_headers(QoreHashNode& h, Pred match, ExceptionSink* xsink) {
    std::vector<std::string> keys;
    ConstHashIterator hi(&h);
    while (hi.next()) {
        if (match(hi.getKey())) {
            keys.push_back(hi.getKey());
        }
    }
    for (const std::string& key : keys) {
        h.removeKey(key.c_str(), xsink);
    }
}

// returns a new reference to the headers of a canonical conn_mgr response with lower-case names, if any
static QoreHashNode* get_response_headers_ref(const QoreHashNode* src) {
    QoreValue v = src->getKeyValue("headers");
    return v.getType() == NT_HASH ? v.get<const QoreHashNode>()->hashRefSelf() : nullptr;
}

// returns the headers of a canonical conn_mgr response with their names as received; HTTP/2 and HTTP/3 carry
// lower-case names on the wire, so their lower-case headers are returned when no separate raw headers are present
static QoreValue get_response_headers_raw(const QoreHashNode* src) {
    QoreValue v = src->getKeyValue("headers_raw");
    return v.getType() == NT_HASH ? v : src->getKeyValue("headers");
}

// returns true if a request header hash has the given header, compared case-insensitively
static bool has_header(const QoreHashNode& h, const char* name) {
    ConstHashIterator hi(&h);
    while (hi.next()) {
        if (!qore_ascii_strcasecmp(hi.getKey(), name)) {
            return true;
        }
    }
    return false;
}

//! State of a request chain that follows HTTP redirects
/** The chain owns the metadata reported for the redirects followed and the origin-bound headers of the original
    request, which are sent only while a request targets the original origin.
*/
struct HttpRedirectChain {
    //! The connection of the original request; its origin is the only one that receives origin-bound headers
    con_info origin;
    //! The origin the client's configured credentials belong to, which is the origin of the client's URL
    /** The same as @ref origin for a request sent to the client's URL.  A request that selects its own target
        keeps them apart: the request's own headers belong to the target it names, while the credentials
        configured on the client still belong only to the client's URL.
    */
    con_info credential_origin;
    //! The number of redirects followed
    int count = 0;
    //! The redirects followed, as a list of HttpRedirectInfo hashes
    QoreListNode* hops = nullptr;
    //! The origin-bound headers of the original request
    QoreHashNode* origin_headers = nullptr;
    //! Additional lower-case names of sensitive headers bound to the original origin, if any
    http_sensitive_header_set_t extra_origin_headers;
    //! True if the first request of the chain was sent to another origin than the client's (a target of sendUrl())
    /** The client's credentials are then used at no request of the chain: a redirect from that target back to the
        client's origin is not a request that the caller made there, so its authentication challenge is not answered,
        it is made without the client certificate and key, and it is not followed if it would send a request body
        there (see isReturnToClientOrigin(); qore#9281)
    */
    bool started_at_other_origin = false;

    DLLLOCAL HttpRedirectChain(const con_info& origin, http_sensitive_header_set_t extra_origin_headers = {})
            : origin(origin), credential_origin(origin), extra_origin_headers(std::move(extra_origin_headers)) {
    }

    //! Creates a chain whose request targets an origin other than the one that configured its credentials
    DLLLOCAL HttpRedirectChain(const con_info& origin, const con_info& credential_origin,
            http_sensitive_header_set_t extra_origin_headers = {}) : origin(origin),
            credential_origin(credential_origin), extra_origin_headers(std::move(extra_origin_headers)) {
    }

    DLLLOCAL HttpRedirectChain(const HttpRedirectChain&) = delete;
    DLLLOCAL HttpRedirectChain& operator=(const HttpRedirectChain&) = delete;

    DLLLOCAL ~HttpRedirectChain() {
        // the values held are strings, lists, and hashes of strings, so releasing them cannot raise an exception
        ExceptionSink xsink;
        if (hops) {
            hops->deref(&xsink);
        }
        if (origin_headers) {
            origin_headers->deref(&xsink);
        }
    }

    //! Returns true if the header is bound to the original origin
    DLLLOCAL bool isOriginBound(const char* name) const {
        return is_origin_bound_header(name, extra_origin_headers.get());
    }

    //! Saves the origin-bound headers of the original request
    DLLLOCAL void init(const QoreHashNode& request_headers, ExceptionSink* xsink) {
        ConstHashIterator hi(&request_headers);
        while (hi.next()) {
            if (!isOriginBound(hi.getKey())) {
                continue;
            }
            if (!origin_headers) {
                origin_headers = new QoreHashNode(autoTypeInfo);
            }
            origin_headers->setKeyValue(hi.getKey(), hi.get().refSelf(), xsink);
        }
    }

    //! Sets the origin-bound headers of a request in the chain according to its target
    DLLLOCAL void applyOriginPolicy(const con_info& target, QoreHashNode& request_headers,
            ExceptionSink* xsink) const {
        remove_request_headers(request_headers, [this](const char* k) { return isOriginBound(k); }, xsink);
        if (!origin_headers || !is_same_origin(origin, target)) {
            return;
        }
        ConstHashIterator hi(origin_headers);
        while (hi.next()) {
            request_headers.setKeyValue(hi.getKey(), hi.get().refSelf(), xsink);
        }
    }

    //! Returns true if a server authentication challenge from the given target may be answered
    /** The client's credentials belong to the origin they were configured for, which is the origin of the
        client's URL.  That is the origin of the original request too, unless the request selected its own
        target, in which case the credentials still belong only to the client's URL.
    */
    DLLLOCAL bool canAuthenticate(const con_info& target) const {
        return !started_at_other_origin && is_same_origin(credential_origin, target);
    }

    //! Returns true if the given target is the client's origin, reached by a chain that started at another origin
    /** Such a request is made without any of the client's credentials (see @ref started_at_other_origin;
        qore#9281)
    */
    DLLLOCAL bool isReturnToClientOrigin(const con_info& target) const {
        return started_at_other_origin && is_same_origin(credential_origin, target);
    }

    //! Returns a copy of the redirects followed, if any
    DLLLOCAL QoreListNode* copyHops() const {
        return hops ? hops->copy() : nullptr;
    }
};

//! The next request in a redirect chain
struct HttpRedirectTarget {
    //! The connection for the next request
    con_info conn;
    //! The request target (path and query) of the next request
    std::string target;
    //! The method of the next request
    const char* method = nullptr;
    //! True if the next request carries no body
    bool drop_body = false;
};

//! The connection that a client is pinned to with HTTPClient::setPersistent() (qore#9677)
/** While the client has one, its requests are sent on this connection only.  The client and each request that started
    while the client was pinned hold it; the connection itself knows nothing of it, so there is no reference cycle.

    The connection is held against the idle timeout and the maximum age of its pool while the client is pinned to it.
    The client ends the hold with release() or kill() under its own lock, so that a hold that it sets afterwards on
    the same connection is not ended by a request that still has the old pin.

    The last reference to a pin releases a reference to its connection, which can close it, and must not be released
    with the client's lock held.
*/
class HttpConnectionPin {
public:
    //! Takes the reference to a connection that qore_http_manager_ops::pinConnection() returned with its hold
    DLLLOCAL explicit HttpConnectionPin(HttpClientConnectionBase* conn) : conn(conn) {
        assert(conn);
    }

    DLLLOCAL ~HttpConnectionPin() {
        ExceptionSink xsink;
        conn->deref(&xsink);
        xsink.clear();
    }

    HttpConnectionPin(const HttpConnectionPin&) = delete;
    HttpConnectionPin& operator=(const HttpConnectionPin&) = delete;

    //! Returns the connection
    DLLLOCAL HttpClientConnectionBase* get() const {
        return conn;
    }

    //! Returns true if no request can be sent on the connection any more
    DLLLOCAL bool isDead() const {
        return dead.load(std::memory_order_acquire) || conn->isClosed() || conn->isDraining()
            || conn->isInvalidated();
    }

    //! Applies the client's settings for its responses to the connection, which need no other connection
    /** Called with the lock of the client's connection manager held (qore_httpclient_priv::conn_mgr_lock)

        @param max_size the maximum size of a response body received into memory; 0 = no limit
        @param enc the encoding assumed for text whose encoding is not determined otherwise
    */
    DLLLOCAL void applyResponseSettings(int64 max_size, const QoreEncoding* enc) {
        if (applied_max_size != max_size) {
            conn->setMaxResponseBodySizeHook(max_size);
            applied_max_size = max_size;
        }
        if (applied_enc != enc) {
            conn->setAssumedEncodingHook(enc);
            applied_enc = enc;
        }
    }

    //! Ends the hold on the connection when the client is unpinned; called with the client's lock held
    DLLLOCAL void release() {
        // a pin that was killed has no hold any more
        if (!dead.load(std::memory_order_relaxed)) {
            conn->setIdleCloseHold(false);
        }
    }

    //! Ends the hold and the use of the connection for a client that stays pinned; called with the client's lock held
    DLLLOCAL void kill() {
        release();
        dead.store(true, std::memory_order_release);
    }

    //! The turn of a blocking request on a connection that serves one request at a time
    /** Taken by a request for all of its messages: its redirects and authentication retries follow without a request
        of another thread in between
    */
    class Turn {
    public:
        DLLLOCAL Turn() = default;

        DLLLOCAL ~Turn() {
            if (pin) {
                {
                    std::lock_guard<std::mutex> l(pin->turn_lock);
                    assert(pin->turn_tid == q_gettid());
                    pin->turn_tid = -1;
                }
                pin->turn_cond.notify_one();
            }
        }

        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;

        //! Waits for the turn
        /** @param p the pin, which must exist as long as this object
            @param timeout_ms the longest wait in milliseconds; <= 0: no limit
            @param xsink raises \c PERSISTENCE-ERROR if the wait timed out, or if this thread has the turn already: a
            request made by a callback of another one would wait for itself; or the cancellation of the thread

            @return 0 if this object has the turn, -1 if an exception was raised
        */
        DLLLOCAL int take(HttpConnectionPin& p, int timeout_ms, ExceptionSink* xsink) {
            assert(!pin);
            std::unique_lock<std::mutex> l(p.turn_lock);
            int tid = q_gettid();
            if (p.turn_tid == tid) {
                l.unlock();
                xsink->raiseException("PERSISTENCE-ERROR", "the connection that the client is bound to with "
                    "HTTPClient::setPersistent() is in use by a request of the same thread, and no other connection "
                    "can be used");
                return -1;
            }
            if (p.turn_tid != -1) {
                std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                    + std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 0);
                while (p.turn_tid != -1) {
                    int rc = qore_cond_wait_cancellable(p.turn_cond, l, timeout_ms > 0 ? &deadline : nullptr, xsink,
                        "waiting for the connection of a persistent HTTP client");
                    if (rc == QORE_COND_RESULT_INTERRUPTED) {
                        assert(*xsink);
                        // a wakeup that this thread consumed is passed on
                        l.unlock();
                        p.turn_cond.notify_one();
                        return -1;
                    }
                    if (rc == QORE_COND_RESULT_TIMEOUT && p.turn_tid != -1) {
                        l.unlock();
                        xsink->raiseException("PERSISTENCE-ERROR", "timed out after %d ms waiting for the connection "
                            "that the client is bound to with HTTPClient::setPersistent(), which is in use by a "
                            "request of another thread", timeout_ms);
                        return -1;
                    }
                }
            }
            p.turn_tid = tid;
            pin = &p;
            return 0;
        }

    private:
        //! the pin whose turn this object has, if any
        HttpConnectionPin* pin = nullptr;
    };

private:
    //! the connection (referenced)
    HttpClientConnectionBase* conn;
    //! true once the client changed to a target or settings that the connection does not serve
    std::atomic<bool> dead{false};
    //! the settings that applyResponseSettings() applied; none of the client's before its first call
    int64 applied_max_size = -1;
    const QoreEncoding* applied_enc = nullptr;
    //! protects @ref turn_tid
    std::mutex turn_lock;
    //! notified when the turn ends
    std::condition_variable turn_cond;
    //! the thread of the request that has the turn, or -1
    int turn_tid = -1;
};

//! One consistent copy of the client's URL, proxy URL and default path (qore#9291, qore#9509)
/** Taken once per request under the client's lock; the request derives everything from the copy that depends on the
    client's URL: its target, the credentials that belong to the origin of the URL, the Host header and the origin
    decisions of redirects; and everything that depends on the client's proxy: the proxy that the connection manager
    of the request connects through, the Proxy-Authorization value that it sends there and the credentials that
    answer a 407 challenge of that proxy, so that a setProxyURL() in another thread meanwhile cannot combine the
    proxy of one URL with the credentials of another
*/
struct ClientUrlSnapshot {
    //! The client's URL
    con_info conn;
    //! The client's proxy URL (empty if none)
    con_info proxy;
    //! The client's default path
    std::string default_path;
    //! The generation of the client's URL and proxy settings that the copy was taken at (see
    //! qore_httpclient_priv::settings_gen; qore#9509)
    uint64_t settings_gen = 0;
    //! The generation of the socket's TLS and assumed-encoding settings that the copy was taken at (qore#9674)
    uint64_t tls_settings_gen = 0;

    //! Copy-on-write immutable snapshots of default headers and protocol map taken under the client's lock (qore#9664)
    std::shared_ptr<const header_map_t> default_headers;
    std::shared_ptr<const prot_map_t> prot_map;
    //! Encoding and scalar option values taken under the client's lock (qore#9664)
    const QoreEncoding* enc = nullptr;
    //! Effective encoding (enc if set, otherwise the socket's encoding, read under msock->m; qore#9664)
    const QoreEncoding* effective_enc = nullptr;
    //! Assumed HTTP encoding taken under msock->m (qore#9674)
    const QoreEncoding* assumed_encoding = nullptr;
    //! TLS settings taken under msock->m so a request uses one generation completely (qore#9674)
    int ssl_verify_mode = QORE_SSL_VERIFY_MODE_UNSET;
    bool accept_all_certs = false;
    std::string ssl_ca_file;
    std::string ssl_ca_path;
    std::shared_ptr<QoreSSLTrustStore> ssl_trust_store;
    std::string ssl_pinned_cert_der;
    std::shared_ptr<QoreSSLCertificate> client_cert;
    std::shared_ptr<QoreSSLPrivateKey> client_key;
    int timeout = HTTPCLIENT_DEFAULT_TIMEOUT;
    int connect_timeout_ms = HTTPCLIENT_DEFAULT_CONNECT_TIMEOUT;
    int max_redirects = HTTPCLIENT_DEFAULT_MAX_REDIRECTS;
    int default_port = HTTPCLIENT_DEFAULT_PORT;
    int64 max_response_body_size = 0;
    bool http11 = true;
    bool error_passthru = false;
    bool redirect_passthru = false;
    bool encoding_passthru = false;
    bool pre_encoded_urls = false;
    //! The connection that the client was pinned to when the copy was taken, if any (qore#9677)
    std::shared_ptr<HttpConnectionPin> pin;

    DLLLOCAL ClientUrlSnapshot() = default;
};

//! The target of a request that selects its own URL instead of using the client's
/** Resolved once before the request is sent; the client's own URL and configuration are never changed, so
    requests that select different targets can run at the same time on one client.
*/
struct HttpRequestTarget {
    //! Consistent snapshot of the client's URL, proxy, headers, protocol map, encoding, and scalar options taken
    //! under the client's lock when the target was resolved (qore#9281, qore#9509, qore#9664)
    ClientUrlSnapshot client_snapshot;
    //! The connection of the target
    con_info conn;
    //! The request target (path and query); already percent-encoded
    std::string target;
};

//! A connection manager kept in @ref qore_httpclient_priv::stale_conn_mgrs, tagged with its exact generation (qore#9674)
struct StaleConnMgr {
    std::shared_ptr<HttpClientConnectionManagerBase> mgr;
    uint64_t settings_gen = 0;
    uint64_t tls_settings_gen = 0;
    //! True for derived cross-origin / redirect-retry managers that must not be shared with ordinary lookups
    bool derived = false;
};

//! The connection managers that a client derives from its own for requests that must not use some of its settings
/** Each is made from the client's manager on first use, only when the client's settings differ for it, and is
    replaced, retired and closed with the client's manager
*/
struct HttpDerivedConnMgrs {
    //! The manager of the requests to another origin than the client's (see set_cross_origin_tls_options();
    //! qore#9201)
    std::shared_ptr<HttpClientConnectionManagerBase> xo;
    //! The manager of the requests to the client's origin that a chain started at another origin leads back to: the
    //! client's settings without the client certificate and key (see HttpRedirectChain::isReturnToClientOrigin();
    //! qore#9281)
    std::shared_ptr<HttpClientConnectionManagerBase> ret;
    //! The managers made for requests whose copy of the client's settings was older than the client's settings and
    //! than its manager (see qore_httpclient_priv::getConnMgr(); qore#9509, qore#9674)
    std::vector<StaleConnMgr> stale;

    DLLLOCAL explicit operator bool() const {
        return xo || ret || !stale.empty();
    }
};

// ============================================================================
// LEGACY RESPONSE SHAPE ADAPTERS
// ----------------------------------------------------------------------------
// The C++ connection manager produces ONE canonical response hash shape for
// every request — the one documented by the HttpClientResponseInfo hashdecl
// in qlib/HttpClientIo/HttpClientIo.qm:
//
//     { status_code, status_message, http_version,
//       headers, headers_raw, body }
//
// Pure-async callers (HttpClientConnectionManager.qc, HttpClientIo,
// RestClientIo, their DataProviders) consume that shape directly.  No code
// in that path is allowed to add ad-hoc fields, flatten nested data, or
// duplicate values into multiple slots.
//
// TWO legacy callers still expect different response shapes, and they are
// fed by the adapters in this section — nothing else:
//
//   1. qore_httpclient_priv::send_internal_conn_mgr → transformConnMgrResponse
//        feeds the sync HTTPClient::send()/get()/post()/… API, which
//        predates nested headers and expects them flattened to the top
//        level alongside status_code and body.  Matches the legacy
//        readHTTPHeader() response format.
//
//   2. HttpClientConnMgrPollOp::getOutput → toLegacyPollApiOutputShape
//        feeds HTTPClient::startPollSendRecv(...).getOutput(), which
//        predates the nested-headers design and expects the shape
//          { code,
//            info: { response-headers, response-headers-raw, response-body },
//            response-body }
//        where response-body is intentionally present at BOTH positions
//        for backward compatibility with existing poll-API consumers
//        that read either location.  This matches what the pre-conn_mgr
//        HttpClientConnectSendRecvPollOperation::getOutput() produced.
//
// NEW CODE MUST NOT ADD TO THIS SECTION.  If you need a different shape
// for a new async API, read HttpClientResponseInfo directly and do the
// transformation at the call site you introduce.  Any future legacy
// adapter (if one is ever needed again) goes in its own named function
// right here, in this section, with this same guardrail.
// ============================================================================

// Transform a clean HttpClientResponseInfo-shaped response hash into the
// legacy sync HTTPClient shape that send_internal's redirect/auth/encoding
// logic expects.  Only called from @c send_internal_conn_mgr.
//
// See LEGACY RESPONSE SHAPE ADAPTERS block above for the rationale and
// the full list of callers — do not reuse this function for anything else.
// the fields of the response are given under "headers" and "trailers", and at the top level too (matching the
// readHTTPHeader format), except a field whose name is a key of the response or one that this file reads from the
// response itself (qore#6811); the copies at the top level are used by the processing of the response here, and are
// removed from the hash given to the caller when the http_fields_at_top_level option is off (see
// remove_http_field_copies())
static bool is_internal_response_key(const char* name) {
    return !strcmp(name, "protocol") || !strncmp(name, "_qore_", 6);
}

static QoreHashNode* transformConnMgrResponse(QoreHashNode* src, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);

    // Copy top-level scalar fields
    QoreValue v = src->getKeyValue("status_code");
    if (!v.isNullOrNothing()) {
        result->setKeyValue("status_code", v.refSelf(), xsink);
    }
    v = src->getKeyValue("status_message");
    if (!v.isNullOrNothing()) {
        result->setKeyValue("status_message", v.refSelf(), xsink);
    }
    v = src->getKeyValue("http_version");
    if (!v.isNullOrNothing()) {
        result->setKeyValue("http_version", v.refSelf(), xsink);
    }

    // the header fields, also at the top level; a field never replaces a key of the response
    v = src->getKeyValue("headers");
    if (v.getType() == NT_HASH) {
        const QoreHashNode* hdrs = v.get<const QoreHashNode>();
        ConstHashIterator hi(hdrs);
        while (hi.next()) {
            const char* key = hi.getKey();
            if (!qore_http_is_reserved_field_name(key) && !is_internal_response_key(key)) {
                result->setKeyValue(key, hi.get().refSelf(), xsink);
            }
        }
        result->setKeyValue("headers", hdrs->hashRefSelf(), xsink);
    } else {
        result->setKeyValue("headers", new QoreHashNode(autoTypeInfo), xsink);
    }

    // the trailer fields of the response, if any (HTTP/1.1 chunked, HTTP/2, HTTP/3)
    v = src->getKeyValue("trailers");
    if (v.getType() == NT_HASH && !v.get<const QoreHashNode>()->empty()) {
        result->setKeyValue("trailers", v.refSelf(), xsink);
    }

    // Copy body if present
    v = src->getKeyValue("body");
    if (!v.isNullOrNothing()) {
        result->setKeyValue("body", v.refSelf(), xsink);
    }

    return result.release();
}

//! The part of a response event that belongs after the response header (qore#9718)
/** The I/O thread can give the header of a streamed response in one event with body data, the end of the response and
    its trailer fields: HTTP/2 when the whole response arrived before the header was given, and HTTP/3 whenever body
    data arrived with the header.  A caller that takes only the header from the event keeps the rest with this class for
    the reads that follow, which give it before what the channel holds.

    The end of the response is not kept: the channel is closed after the event that ends the response, and a read finds
    the end there.  An event with an error has no header (AbstractAsyncAction::executeError()); it is raised.
*/
class ResponseEventRest {
public:
    //! The body data; nullptr if there is none
    SimpleRefHolder<BinaryNode> body;
    //! The trailer fields; nullptr if there are none
    ReferenceHolder<QoreHashNode> trailers;

    DLLLOCAL ResponseEventRest() : trailers(nullptr) {
    }

    //! Takes references of the values in the event, or in a response hash made from it, in place of those held
    /** The event is only read, as the I/O thread can still hold a reference to it.  All memory is allocated here, so
        that the values can be stored later without an error in between.
    */
    DLLLOCAL void set(const QoreHashNode& event) {
        body = nullptr;
        trailers = nullptr;
        QoreValue v = event.getKeyValue("body");
        if (v.getType() == NT_BINARY) {
            if (v.get<const BinaryNode>()->size()) {
                body = v.get<const BinaryNode>()->binRefSelf();
            }
        } else if (v.getType() == NT_STRING) {
            // the string can be an inline short string, which has no node (issue #7038); the reads give binary data
            QoreStringDataHelper str(v);
            if (str.size()) {
                body = new BinaryNode;
                body->append(str.c_str(), str.size());
            }
        }
        v = event.getKeyValue("trailers");
        if (v.getType() == NT_HASH && !v.get<const QoreHashNode>()->empty()) {
            trailers = v.get<const QoreHashNode>()->hashRefSelf();
        }
    }

    //! Returns a new reference to the body data, or nullptr; raises no error
    DLLLOCAL BinaryNode* refBody() const {
        return body ? body->binRefSelf() : nullptr;
    }

    //! Returns a new reference to the trailer fields, or nullptr; raises no error
    DLLLOCAL QoreHashNode* refTrailers() const {
        return trailers ? trailers->hashRefSelf() : nullptr;
    }
};

// Removes the "headers" and "trailers" sub-hashes from info."response-headers", as consumers of
// info."response-headers" read it as the header fields of the response (qore#6811)
/* info."response-headers" is the response hash made by transformConnMgrResponse() itself while the response is
   processed, as in earlier versions, so that the processing is seen in it; this is done when the request is done, and
   for the copies of info given to a receive callback
*/
static void fix_info_response_headers(QoreHashNode* info, ExceptionSink* xsink) {
    if (!info) {
        return;
    }
    QoreValue v = info->getKeyValue("response-headers");
    if (v.getType() != NT_HASH) {
        return;
    }
    const QoreHashNode* ans = v.get<const QoreHashNode>();
    if (!ans->existsKey("headers") && !ans->existsKey("trailers")) {
        return;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    ConstHashIterator hi(ans);
    while (hi.next()) {
        const char* key = hi.getKey();
        if (strcmp(key, "headers") && strcmp(key, "trailers")) {
            rv->setKeyValue(key, hi.get().refSelf(), xsink);
        }
    }
    info->setKeyValue("response-headers", rv.release(), xsink);
}

// Returns a copy of info for a receive callback, with info."response-headers" as fix_info_response_headers() gives it
static QoreHashNode* copy_info_for_callback(const QoreHashNode* info, ExceptionSink* xsink) {
    if (!info) {
        return nullptr;
    }
    QoreHashNode* rv = info->copy();
    fix_info_response_headers(rv, xsink);
    return rv;
}

// Returns the response hash given to the caller of a blocking HTTPClient method when the http_fields_at_top_level
// option is off: the hash made by transformConnMgrResponse() without the copies of the header and trailer fields at
// its top level (qore#6811); takes the reference of h
static QoreHashNode* remove_http_field_copies(QoreHashNode* h, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> src(h, xsink);
    if (!h) {
        return nullptr;
    }
    // only the header fields are copied to the top level (see transformConnMgrResponse())
    QoreValue v = h->getKeyValue("headers");
    const QoreHashNode* hdrs = v.getType() == NT_HASH ? v.get<const QoreHashNode>() : nullptr;
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    ConstHashIterator hi(h);
    while (hi.next()) {
        const char* key = hi.getKey();
        if (hdrs && !qore_http_is_reserved_field_name(key) && !is_internal_response_key(key)
            && hdrs->existsKey(key)) {
            continue;
        }
        rv->setKeyValue(key, hi.get().refSelf(), xsink);
    }
    return rv.release();
}

// Returns true if a character separates the segments of a text for mask_text_url_user_info()
static bool is_url_segment_separator(char c) {
    return c == '/' || c == '\\' || c == '\r' || c == '\n';
}

// Returns true if a character is ASCII white space
static bool is_ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

// Returns true if a character is "/" or "\\", which a URL parser takes for "/" after a special scheme
static bool is_url_slash(char c) {
    return c == '/' || c == '\\';
}

// Returns true if a special scheme (http, https, ws, wss, ftp), whose authority a URL parser finds after any number
// of slashes or backslashes, ends with the ":" at colon; with boundary, only if no letter, digit or "_" is before it
static bool is_special_scheme_colon(const std::string& str, size_t colon, size_t min, bool boundary) {
    static const char* schemes[] = {"https", "http", "wss", "ws", "ftp"};
    if (str[colon] != ':') {
        return false;
    }
    for (const char* scheme : schemes) {
        size_t len = strlen(scheme);
        if (colon < min + len) {
            continue;
        }
        size_t start = colon - len;
        if (qore_ascii_strncasecmp(str.data() + start, scheme, len)) {
            continue;
        }
        if (boundary && start > 0) {
            char c = str[start - 1];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') {
                continue;
            }
        }
        return true;
    }
    return false;
}

// Masks the user information of every URL in a string, as http_mask_text_url_user_info() of the HttpServerUtil module
// does: the text is taken in segments separated by "/", "\\", CR and LF; the user information of a URL ends at the
// last "@" of a segment, and starts at the start of a segment after two of "/" and "\\", or after a special scheme
// and one of them, or after the first special scheme in the segment ("http:u:p@h"); it is replaced with "<masked>";
// returns true if the string was changed (qore#9392)
// INVARIANT: the time taken is linear in the size of the string: each segment is scanned a constant number of times
static bool mask_text_url_user_info_intern(std::string& str) {
    std::string rv;
    size_t copied = 0;
    bool changed = false;
    size_t n = str.size();
    size_t s = 0;
    while (s <= n) {
        // find the end of the segment and its last "@"
        size_t e = s;
        size_t last_at = std::string::npos;
        while (e < n && !is_url_segment_separator(str[e])) {
            if (str[e] == '@') {
                last_at = e;
            }
            ++e;
        }
        if (last_at != std::string::npos) {
            size_t m = std::string::npos;
            if (s >= 2 && is_url_slash(str[s - 1]) && is_url_slash(str[s - 2])) {
                m = s;
            } else if (s >= 2 && is_url_slash(str[s - 1]) && is_special_scheme_colon(str, s - 2, 0, false)) {
                m = s;
            } else {
                for (size_t j = s; j < last_at; ++j) {
                    if (is_special_scheme_colon(str, j, s, true)) {
                        m = j + 1;
                        break;
                    }
                }
            }
            if (m != std::string::npos) {
                rv.append(str, copied, m - copied);
                rv += "<masked>";
                // the "@" is kept
                copied = last_at;
                changed = true;
            }
        }
        s = e + 1;
    }
    if (!changed) {
        return false;
    }
    rv.append(str, copied, std::string::npos);
    str.swap(rv);
    return true;
}

// Masks the user information of every URL in a string (see mask_text_url_user_info_intern()); as a URL parser removes
// the tabs of a URL before parsing it ("ht\ttp:/\t/u:p@h"), if the text without its tabs has user information that
// the text has not, the text without its tabs is given, masked, as http_mask_text_url_user_info() of the
// HttpServerUtil module does; returns true if the string was changed (qore#9392)
static bool mask_text_url_user_info(std::string& str) {
    // a match can replace "<masked>" with itself, so a change is found by comparing the strings
    std::string orig = str;
    mask_text_url_user_info_intern(str);
    if (str.find('\t') != std::string::npos && str.find('@') != std::string::npos) {
        std::string untabbed;
        untabbed.reserve(str.size());
        for (char c : str) {
            if (c != '\t') {
                untabbed += c;
            }
        }
        std::string masked = untabbed;
        mask_text_url_user_info_intern(masked);
        if (masked != untabbed) {
            str.swap(masked);
        }
    }
    return str != orig;
}

// Masks the user information of a URL without "//" at the given offset of the value of a header that carries a
// URL ("user:password@host"), as http_mask_url_header_user_info() of the HttpServerUtil module does: the text before
// the last "@" before the first "/" or "\\" is replaced with "<masked>", as a password can hold any other character; a
// value that starts with "/" or "\\" (after white space and a quote or "<") is a path; returns true if the string was
// changed (qore#9392)
static bool mask_schemeless_url_user_info(std::string& str, size_t offset = 0) {
    size_t start = str.find_first_not_of(" \t\r\n\v\f", offset);
    if (start != std::string::npos && (str[start] == '"' || str[start] == '\'' || str[start] == '<')) {
        // white space after the quote is kept too
        start = str.find_first_not_of(" \t\r\n\v\f", start + 1);
        if (start == std::string::npos) {
            return false;
        }
    }
    if (start >= str.size() || is_ascii_space(str[start]) || is_url_slash(str[start])) {
        return false;
    }
    size_t end = str.find_first_of("/\\", start);
    size_t at = str.rfind('@', end == std::string::npos ? std::string::npos : end - 1);
    if (at == std::string::npos || at < start) {
        return false;
    }
    str.replace(start, at - start, "<masked>");
    return true;
}

// Masks the user information of a URL without "//" in the value of a Refresh header ("5; url=user:password@host" or
// "5; user:password@host"), as http_mask_url_header_user_info() of the HttpServerUtil module does; returns true if
// the string was changed (qore#9392)
static bool mask_refresh_url_user_info(std::string& str) {
    size_t p = str.find_first_of(";,");
    if (p == std::string::npos) {
        // a delay followed by white space ("5 user:password@host")
        p = str.find_first_not_of(" \t\r\n\v\f");
        size_t end = p == std::string::npos ? p : str.find_first_not_of("0123456789.", p);
        if (end == std::string::npos || end == p || !is_ascii_space(str[end])) {
            return false;
        }
        p = end;
    }
    p = str.find_first_not_of(" \t\r\n\v\f", p + 1);
    if (p == std::string::npos) {
        return false;
    }
    // an optional "url =" and a quote, which mask_schemeless_url_user_info() skips
    if (p + 3 <= str.size() && !qore_ascii_strncasecmp(str.data() + p, "url", 3)) {
        size_t q = str.find_first_not_of(" \t", p + 3);
        if (q != std::string::npos && str[q] == '=') {
            p = q + 1;
        }
    }
    return mask_schemeless_url_user_info(str, p);
}

// The kinds of headers whose values mask_response_arg_value() masks with a rule of their own
enum class UrlHeaderKind {
    None,
    Single,
    Refresh,
};

// Returns the kind of a header whose value can be a URL without "//"
static UrlHeaderKind get_url_header_kind(const char* key) {
    if (!qore_ascii_strcasecmp(key, "location") || !qore_ascii_strcasecmp(key, "content-location")
        || !qore_ascii_strcasecmp(key, "referer") || !qore_ascii_strcasecmp(key, "destination")) {
        return UrlHeaderKind::Single;
    }
    if (!qore_ascii_strcasecmp(key, "refresh")) {
        return UrlHeaderKind::Refresh;
    }
    return UrlHeaderKind::None;
}

// Masks the user information of the URLs in a string of a response for mask_response_arg_value(); returns true if the
// string was changed
static bool mask_response_string(std::string& str, UrlHeaderKind kind) {
    bool changed = mask_text_url_user_info(str);
    if (kind == UrlHeaderKind::Single && mask_schemeless_url_user_info(str)) {
        changed = true;
    } else if (kind == UrlHeaderKind::Refresh && mask_refresh_url_user_info(str)) {
        changed = true;
    }
    return changed;
}

// Returns a copy of a value of the response given in the argument of an HTTP-CLIENT-RECEIVE-ERROR exception with the
// user information of the URLs in its strings masked (see mask_response_string()), except in the response body at
// the top level, which is the data that the caller requested; a header that is not a URL header, such as a custom
// one, can hold a URL with credentials; kind is the kind of the header of the value; a value that cannot be searched
// is masked whole (qore#9392)
static QoreValue mask_response_arg_value(QoreValue v, int depth, UrlHeaderKind kind, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_STRING: {
            // a string can be an inline short string, which get<QoreStringNode>() does not give (#7038)
            QoreStringDataHelper str(v);
            if (!str || !str.getEncoding()->isAsciiCompat()) {
                return new QoreStringNode("<masked>");
            }
            std::string s(str.c_str(), str.size());
            if (!mask_response_string(s, kind)) {
                break;
            }
            return new QoreStringNode(s, str.getEncoding());
        }
        case NT_HASH: {
            if (depth >= 32) {
                return new QoreStringNode("<masked: nested too deeply>");
            }
            const QoreHashNode* h = v.get<const QoreHashNode>();
            ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
            ConstHashIterator hi(h);
            while (hi.next()) {
                const char* key = hi.getKey();
                // the response body is the caller's data; a header or trailer named "body" is not, nor is a copy of
                // one at the top level, as reserved names are not copied there (qore#6811)
                if (!depth && !strcmp(key, "body")) {
                    rv->setKeyValue(key, hi.get().refSelf(), xsink);
                    continue;
                }
                rv->setKeyValue(key, mask_response_arg_value(hi.get(), depth + 1, get_url_header_kind(key), xsink),
                    xsink);
            }
            return rv.release();
        }
        case NT_LIST: {
            if (depth >= 32) {
                return new QoreStringNode("<masked: nested too deeply>");
            }
            const QoreListNode* l = v.get<const QoreListNode>();
            ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
            ConstListIterator li(l);
            while (li.next()) {
                // each value of a header given more than once
                rv->push(mask_response_arg_value(li.getValue(), depth + 1, kind, xsink), xsink);
            }
            return rv.release();
        }
        default:
            break;
    }
    return v.refSelf();
}

// Returns the response hash given in the argument of an HTTP-CLIENT-RECEIVE-ERROR exception for an error status with
// the user information of the URLs of its headers masked (see mask_response_arg_value()); takes the reference of h
static QoreHashNode* mask_response_arg(QoreHashNode* h, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> src(h, xsink);
    if (!h) {
        return nullptr;
    }
    return mask_response_arg_value(h, 0, UrlHeaderKind::None, xsink).get<QoreHashNode>();
}

// Returns the status message of a response for the description of an HTTP-CLIENT-RECEIVE-ERROR exception, with the
// user information of its URLs masked, as a server can send a URL with credentials in it (qore#9392)
static std::string mask_status_message(std::string msg) {
    mask_text_url_user_info(msg);
    return msg;
}

// Transform a clean HttpClientResponseInfo-shaped response hash into the
// legacy HTTPClient poll API shape consumed by
//   hc.startPollSendRecv(...).getOutput()
// which returns:
//
//   { code, info: { response-headers, response-headers-raw,
//                   response-body },
//     response-body }
//
// — response-body lives in BOTH positions (inside info and at the top
// level), matching the pre-conn_mgr @c HttpClientConnectSendRecvPollOperation
// output format: @c processReceivedBody sets @c info->response-body and
// @c getOutput sets @c rv->response-body from @c recv_data_holder.  Existing
// poll-API consumers read either location, so we populate both.
//
// The body is passed in with any Content-Encoding already decoded by the
// operation (with the rules of the blocking API), preserving the contract
// that poll-API callers don't see the compressed bytes.  Without with_body,
// the output has no body: that of an operation that ends with the response
// header can come with the first data of the body, which arrived together with
// the header over HTTP/2 or HTTP/3 (qore#9724).
//
// Only called from @c HttpClientConnMgrPollOp::getOutput.
//
// See LEGACY RESPONSE SHAPE ADAPTERS block above for the rationale and
// the full list of callers — do not reuse this function for anything else.
static QoreHashNode* toLegacyPollApiOutputShape(const QoreHashNode* src, const SimpleValueQoreNode* decoded_body,
        bool with_body, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    QoreValue sc = src->getKeyValue("status_code");
    if (!sc.isNullOrNothing()) {
        result->setKeyValue("code", sc.getAsBigInt(), xsink);
    }

    // The body with any content encoding decoded by the operation with the rules of the blocking API; see
    // HttpClientConnMgrPollOp::decodeResponseBody().  The same reference is used at the top-level and the info
    // sub-hash positions.
    ReferenceHolder<AbstractQoreNode> body_ref(nullptr);
    QoreValue hdrs_v = src->getKeyValue("headers");
    if (decoded_body) {
        body_ref = decoded_body->refSelf();
    } else if (with_body) {
        QoreValue body = src->getKeyValue("body");
        if (body.hasNode()) {
            body_ref = body.getInternalNode()->refSelf();
        }
    }

    // Build the info sub-hash (response-headers, response-headers-raw,
    // response-body).
    ReferenceHolder<QoreHashNode> info_hash(new QoreHashNode(autoTypeInfo), xsink);
    // Build response-headers by merging top-level response metadata
    // (status_code, status_message, http_version) into the headers hash,
    // matching what set_http2_response_info does in the legacy sync path.
    if (hdrs_v.getType() == NT_HASH) {
        ReferenceHolder<QoreHashNode> rh(hdrs_v.get<QoreHashNode>()->copy(), xsink);
        if (!sc.isNullOrNothing()) {
            rh->setKeyValue("status_code", sc.getAsBigInt(), xsink);
        }
        QoreValue sm = src->getKeyValue("status_message");
        if (sm.getType() == NT_STRING) {
            rh->setKeyValue("status_message", sm.refSelf(), xsink);
        } else if (!sc.isNullOrNothing()) {
            rh->setKeyValue("status_message",
                new QoreStringNode(qore_http_client_object_ops::getHttpStatusMessage(
                    (int)sc.getAsBigInt())), xsink);
        }
        QoreValue hv = src->getKeyValue("http_version");
        if (hv.getType() == NT_STRING) {
            rh->setKeyValue("http_version", hv.refSelf(), xsink);
        } else {
            // Infer http_version from protocol or stream_id presence
            QoreValue proto = src->getKeyValue("protocol");
            if (proto.getType() == NT_STRING) {
                QoreStringValueHelper proto_str(proto);
                const char* p = proto_str->c_str();
                if (!strcmp(p, "h2")) {
                    rh->setKeyValue("http_version",
                        new QoreStringNode("2"), xsink);
                } else if (!strcmp(p, "h3")) {
                    rh->setKeyValue("http_version",
                        new QoreStringNode("3"), xsink);
                }
            } else if (!src->getKeyValue("stream_id").isNullOrNothing()) {
                rh->setKeyValue("http_version",
                    new QoreStringNode("2"), xsink);
            }
        }
        info_hash->setKeyValue("response-headers", rh.release(), xsink);
    }
    QoreValue hdrs_raw_v = src->getKeyValue("headers_raw");
    if (hdrs_raw_v.getType() == NT_HASH) {
        info_hash->setKeyValue("response-headers-raw",
            hdrs_raw_v.refSelf(), xsink);
    } else if (hdrs_v.getType() == NT_HASH) {
        // H2/H3 responses have no headers_raw (headers are already
        // lowercase per spec); use the same headers hash.
        info_hash->setKeyValue("response-headers-raw",
            hdrs_v.refSelf(), xsink);
    }
    if (body_ref) {
        info_hash->setKeyValue("response-body", body_ref->refSelf(), xsink);
    }
    // Populate body-content-type from the Content-Type header (matching
    // set_body_content_type_info in the legacy sync path).
    if (hdrs_v.getType() == NT_HASH) {
        const QoreHashNode* hdrs = hdrs_v.get<const QoreHashNode>();
        QoreValue ct = hdrs->getKeyValue("content-type");
        if (ct.getType() == NT_STRING) {
            QoreStringValueHelper cts(ct);
            if (!cts->empty()) {
                const char* s = cts->c_str();
                while (*s == ' ') { ++s; }
                const char* e = s;
                while (*e && *e != ';' && *e != ',') { ++e; }
                if (e > s) {
                    SimpleRefHolder<QoreStringNode> base(new QoreStringNode());
                    base->concat(s, e - s);
                    base->trim();
                    if (!base->empty()) {
                        info_hash->setKeyValue("body-content-type",
                            base.release(), xsink);
                    }
                }
                set_charset_info(xsink, cts->c_str(), **info_hash);
            }
        }
    }
    // Populate response-uri (matching setConnMgrResponseUri in the sync
    // path).  The poll path's raw response may not have protocol/
    // http_version, so derive the version from stream_id presence.
    if (!sc.isNullOrNothing()) {
        QoreValue sm_val = src->getKeyValue("status_message");
        std::string sm_storage;
        const char* sm_str = "";
        if (sm_val.getType() == NT_STRING) {
            QoreStringValueHelper sm(sm_val);
            sm_storage = sm->c_str();
            sm_str = sm_storage.c_str();
        }
        if (!sm_str[0]) {
            sm_str = qore_http_client_object_ops::getHttpStatusMessage(
                (int)sc.getAsBigInt());
        }
        const char* ver = "HTTP/1.1";
        QoreValue proto = src->getKeyValue("protocol");
        QoreValue hv_src = src->getKeyValue("http_version");
        if (proto.getType() == NT_STRING) {
            QoreStringValueHelper proto_str(proto);
            const char* p = proto_str->c_str();
            if (!strcmp(p, "h2")) {
                ver = "HTTP/2";
            } else if (!strcmp(p, "h3")) {
                ver = "HTTP/3";
            } else if (hv_src.getType() == NT_STRING) {
                // H1 with explicit version — build URI inline to avoid
                // a static buffer (thread safety)
                QoreStringValueHelper hv(hv_src);
                QoreStringNode* uri = new QoreStringNodeMaker("HTTP/%s %d %s",
                    hv->c_str(), (int)sc.getAsBigInt(), sm_str);
                info_hash->setKeyValue("response-uri", uri, xsink);
                ver = nullptr;  // skip default URI below
            }
        } else if (!src->getKeyValue("stream_id").isNullOrNothing()) {
            ver = "HTTP/2";
        }
        if (ver) {
            QoreStringNode* uri = new QoreStringNodeMaker("%s %d %s", ver,
                (int)sc.getAsBigInt(), sm_str);
            info_hash->setKeyValue("response-uri", uri, xsink);
        }
    }
    if (!info_hash->empty()) {
        result->setKeyValue("info", info_hash.release(), xsink);
    }
    // Top-level response-body (legacy consumers read here).
    if (body_ref) {
        result->setKeyValue("response-body", body_ref.release(), xsink);
    }
    return result.release();
}

// Set info["response-uri"] from the conn_mgr response hash (which has keys
// status_code, status_message, protocol).  Matches legacy HTTP/1.x/2/3
// behavior: `HTTP/<version> <code> <message>`.
static void setConnMgrResponseUri(QoreHashNode* info, const QoreHashNode* src,
        ExceptionSink* xsink) {
    if (!info || !src) {
        return;
    }
    QoreValue sc = src->getKeyValue("status_code");
    if (sc.isNullOrNothing()) {
        return;
    }
    QoreValue msg = src->getKeyValue("status_message");
    std::string msg_storage;
    const char* msg_str = "";
    if (msg.getType() == NT_STRING) {
        QoreStringValueHelper msg_helper(msg);
        msg_storage = msg_helper->c_str();
        msg_str = msg_storage.c_str();
    }
    QoreValue proto = src->getKeyValue("protocol");
    std::string proto_storage;
    const char* proto_str = "h1";
    if (proto.getType() == NT_STRING) {
        QoreStringValueHelper proto_helper(proto);
        proto_storage = proto_helper->c_str();
        proto_str = proto_storage.c_str();
    }
    // Map protocol token (h1/h2/h3) to HTTP version label
    const char* ver;
    if (!strcmp(proto_str, "h2")) {
        ver = "HTTP/2";
    } else if (!strcmp(proto_str, "h3")) {
        ver = "HTTP/3";
    } else {
        // For h1, prefer the http_version field if present
        QoreValue hv = src->getKeyValue("http_version");
        if (hv.getType() == NT_STRING) {
            QoreStringValueHelper hv_str(hv);
            QoreStringNode* rv = new QoreStringNodeMaker("HTTP/%s %d %s",
                hv_str->c_str(), (int)sc.getAsBigInt(), msg_str);
            info->setKeyValue("response-uri", rv, xsink);
            return;
        }
        ver = "HTTP/1.1";
    }
    QoreStringNode* rv = new QoreStringNodeMaker("%s %d %s", ver,
        (int)sc.getAsBigInt(), msg_str);
    info->setKeyValue("response-uri", rv, xsink);
}

/** Counted: the client (QoreHttpClientObject) holds one reference, and each of its poll operations holds one until it is
    destroyed (see HttpClientPrivRef), as an operation can outlive the client.  The client ends its use of this object in
    clientDestroyed(): everything that belongs to the client's connections is closed and released there, so the last
    release, which can be made by an operation on any thread, only frees memory.

    An operation may use only what stays valid after clientDestroyed(): the atomic members, @ref conn_mgr and the other
    connection managers under @ref conn_mgr_lock (there are none then), and the event sink, which has locks of its own.
    It must not use @ref msock, nor anything that is protected by the client's lock.
*/
struct qore_httpclient_priv : public QoreReferenceCounter {
    //! The socket of the client; nullptr once the client has been destroyed
    my_socket_priv* msock;

    //! Reports the protocol events of the client's requests; see setEventQueueUnlocked()
    /** Never nullptr; created with the client and released with it.  A request in flight holds its own
        reference, so a sink outlives the client when a request does.
    */
    HttpClientEventSink* event_sink;

    //! Copy-on-write protocol map; replaced under msock->m on mutation so request snapshots share it lock-free (qore#9664)
    std::shared_ptr<const prot_map_t> prot_map;

    con_info connection, proxy_connection;

    // Only HTTP handshakes at the configured origins receive these objects. In particular, the raw Socket
    // methods inherited by HTTPClient must never inherit them as reusable socket credentials.
    SimpleRefHolder<QoreSSLCertificate> owned_cert;
    SimpleRefHolder<QoreSSLPrivateKey> owned_key;
    std::unique_ptr<const con_info> owned_origin;
    std::vector<con_info> additional_credential_origins;

    DLLLOCAL QoreSSLCertificate* httpCertificate() {
        return msock->opaque_cert ? *owned_cert : msock->cert;
    }

    DLLLOCAL QoreSSLPrivateKey* httpKey() {
        return msock->opaque_key ? *owned_key : msock->pk;
    }

    DLLLOCAL int checkCredentialOrigin(const con_info& target, const char* scheme, ExceptionSink* xsink) const {
        if (!owned_origin) {
            return 0;
        }
        if (target.has_url() && scheme && !qore_ascii_strcasecmp(scheme, target.ssl ? "https" : "http")) {
            if (is_same_origin(*owned_origin, target)) {
                return 0;
            }
            size_t checked = 0;
            for (const auto& origin : additional_credential_origins) {
                if (!(++checked % 100) && qore_check_cancel(xsink, "checking TLS credential origins")) {
                    return -1;
                }
                if (is_same_origin(origin, target)) {
                    return 0;
                }
            }
        }
        xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR",
            "TLS client credentials are restricted to the configured origins");
        return -1;
    }

    // issue #3978: default output encoding
    const QoreEncoding* enc = nullptr;

    bool
        // are we using http 1.1 or 1.0?
        http11 = true,
        // when set, TCP_NODELAY is used on the socket
        nodelay = false,
        /** means that a CONNECT message has been processed and the connection is now made as if it were directly with
            the client
        */
        proxy_connected = false,
        // HTTP response errors do not result in exceptions being thrown
        error_passthru = false,
        // redirect messages will not be processed but rather passed to the caller
        redirect_passthru = false,
        // known content encodings are not decoded when set
        encoding_passthru = false,
        // if URLs are pre-encoded
        pre_encoded_urls = false,
        // h2c upgrade is pending (for HTTP2_MODE_H2C_UPGRADE)
        h2c_upgrade_pending = false
        ;

    // HTTP/2 is currently active on the connection
    // Atomic: set after each request of the connection manager path, which runs without priv->m in the threads that
    // call sendUrl() on one client at once, and read from public isHttp2Active() without locking (qore#7720)
    std::atomic<bool> http2_active{false};

    // The protocol of the response of the last request that selected its own target (sendUrl()), which
    // getHttpVersion() reports: 0 if the last request was the client's own (the protocol flags then report it), 1 for
    // HTTP/1.x, 2 for HTTP/2, 3 for HTTP/3; cleared wherever the client's own protocol state is set (qore#7720)
    std::atomic<int> last_url_protocol{0};

    // HTTP/2 mode (HTTP2_MODE_DISABLED, HTTP2_MODE_AUTO, HTTP2_MODE_REQUIRED, HTTP2_MODE_H2C_*)
    // Atomic: may be read from send_internal without priv->m while set
    // by setHTTPVersion / setHttp2Mode under priv->m
    std::atomic<int> http2_mode{HTTP2_MODE_AUTO};

    // HTTP/3 mode (HTTP3_MODE_DISABLED, HTTP3_MODE_AUTO, HTTP3_MODE_REQUIRED)
    // Atomic: may be read from I/O thread while set from API thread
    std::atomic<int> http3_mode{HTTP3_MODE_AUTO};

    // HTTP/3 is currently active on the connection
    // Atomic: read from public isHttp3Active() without locking
    std::atomic<bool> http3_active{false};

    // Alt-Svc cache entry; its times are seconds on the monotonic clock (altSvcNow()): the lifetime (ma=) and the
    // retry backoff are intervals, which a step of the system clock must not end or extend (#6166)
    struct AltSvcEntry {
        int port;                    // QUIC port from Alt-Svc header
        int64 expiry;                // When this entry expires
        int64 retry_after{0};        // After QUIC failure, don't retry before this time
    };

    //! Returns the time for the Alt-Svc cache: seconds on the monotonic clock (#6166)
    DLLLOCAL static int64 altSvcNow() {
        return q_get_monotonic_us() / 1000000;
    }

    //! the connection managers that the client has replaced and retired, kept until their connections have closed
    //! (qore#7741), and those that are about to be retired (see ConnMgrRetirement); protected by @ref retired_lock
    std::vector<std::shared_ptr<HttpClientConnectionManagerBase>> retired_mgrs;
    //! a leaf lock; taken with @ref conn_mgr_lock held when a manager goes from the client to the list (qore#9663)
    std::mutex retired_lock;
    //! the number of retired managers, read without the lock to skip reaping when there are none
    std::atomic<size_t> retired_count{0};

    // Alt-Svc cache: "host:port" → {quic_port, expiry}
    // Thread safety: protected by alt_svc_lock, a leaf lock: the requests of the connection manager path read and
    // update it without msock->m, from all the threads that send requests on the client at once (qore#7720)
    // (an ordered map: its keys need no hash, qore#7750)
    std::map<std::string, AltSvcEntry> alt_svc_cache;
    std::mutex alt_svc_lock;

    // Current HTTP/2 stream ID (for WebSocket over HTTP/2)
    int32_t h2_stream_id = 0;

    // Helper to access the socket's HTTP/2 session
    // NOTE: The h2_session is now stored on the socket, not HTTPClient,
    // so that all layers (Socket, HTTPClient) share the same session
    DLLLOCAL Http2SessionPtr getH2Session() const {
        return msock ? msock->socket->priv->h2_session.get() : Http2SessionPtr();
    }

    DLLLOCAL void setH2Session(const Http2SessionPtr& session) {
        if (msock) {
            msock->socket->priv->h2_session = session;
        }
    }

    DLLLOCAL void clearH2Session() {
        // Reset the shared_ptr - will delete session if this is the last reference
        if (msock) {
            msock->socket->priv->h2_session.reset();
        }
        h2_stream_id = 0;
        http2_active = false;
        last_url_protocol = 0;
    }

    //! Sets the active HTTP/2 stream ID of the client
    DLLLOCAL void setActiveH2StreamId(int32_t stream_id) {
        h2_stream_id = stream_id;
    }

    //! C++ connection manager for async-driven dispatch (Phase P7+).
    /** Lazily created on first use via getConnMgr().  When present, sync
        HTTPClient methods (P8-P11) delegate H1/H2/H3 work through it
        instead of using the legacy sync socket dispatch.  The Qore-level
        HttpClientIo module has its own manager with richer features
        (retry, Alt-Svc, cookies); this one is the minimal C++ base for
        the sync HTTPClient conversion.
    */
    std::shared_ptr<HttpClientConnectionManagerBase> conn_mgr;
    //! true if a connection of @ref conn_mgr has other settings for its responses than the manager's options, as they
    //! were changed while the client was persistent: a request of a client that is not persistent any more replaces the
    //! manager; protected by @ref conn_mgr_lock (qore#9677)
    bool conn_mgr_adjusted = false;
    mutable std::mutex conn_mgr_lock;
    //! The number of upgrades to HTTP/3 made with replaceConnMgrIf(); protected by @ref conn_mgr_lock
    /** The request that made an upgrade falls back from it with fallbackFromUpgrade() only while the client is still
        on the HTTP/3 of that upgrade, whatever manager it has then (qore#9509)
    */
    uint64_t h3_upgrade_epoch = 0;

    //! The connection manager of the requests that a redirect sends to another origin than the original request's
    //! and of the requests that select another origin than the client's (sendUrl(); qore#9281)
    /** Created by getCrossOriginConnMgr() when the TLS settings of @ref conn_mgr are bound to the origin of the
        requests (see tls_options_bound_to_origin()), so that a connection made with them is never used for another
        origin; protected by @ref conn_mgr_lock (qore#9201)
    */
    std::shared_ptr<HttpClientConnectionManagerBase> xo_conn_mgr;
    //! The manager of the client that @ref xo_conn_mgr was made for; protected by @ref conn_mgr_lock
    std::weak_ptr<HttpClientConnectionManagerBase> xo_conn_mgr_base;
    //! The connection manager of the requests to the client's origin that a redirect chain started at another origin
    //! leads back to (sendUrl(); qore#9281)
    /** Created by getCrossOriginConnMgr() when @ref conn_mgr has a client certificate or key, with the same settings
        without them, so that a connection made with them is never used for such a request; protected by
        @ref conn_mgr_lock
    */
    std::shared_ptr<HttpClientConnectionManagerBase> ret_conn_mgr;
    //! The manager of the client that @ref ret_conn_mgr was made for; protected by @ref conn_mgr_lock
    std::weak_ptr<HttpClientConnectionManagerBase> ret_conn_mgr_base;
    //! The managers made for requests whose copy of the client's settings is older than the client's manager
    /** Such a request goes on with the settings of its copy on a manager of its own, which is not the client's, so
        that it neither replaces nor closes the manager of the requests started later; requests of the same older
        generation share one.  getConnMgr() retires one that no request holds any more, and user disconnect/destruction
        retires and closes all of them (qore#9509, qore#9674); protected by @ref conn_mgr_lock
    */
    std::vector<StaleConnMgr> stale_conn_mgrs;
    //! The generation of the client's URL and proxy settings, increased with the client's lock held whenever they
    //! change (setURL(), setSecure(), setProxyURL(), clearProxyURL(), setProxyUserPassword(),
    //! clearProxyUserPassword(), setProxySecure()); each request's copy of them records it (qore#9509)
    std::atomic<uint64_t> settings_gen{0};

    //! The number of user-initiated resets of the client's managers (resetConnMgr()), increased with
    //! @ref conn_mgr_lock held when the managers are detached; a request records it when it gets its manager (see
    //! getConnMgr() and userDisconnectedSince()), so that a manager of its own made after a reset is not taken for
    //! one that the reset closed (qore#9509)
    std::atomic<uint64_t> user_disconnect_gen{0};

    //! The fields of a response are also given at the top level of its hash (deprecated; qore#6811)
    /** Atomic as it is read by the requests without the lock of the client
    */
    std::atomic<bool> http_fields_at_top_level{true};

    //! Channel for conn_mgr streaming receive (sendAndStream mode).
    /** When non-null, readHTTPChunk/readServerSentEvent read from this
        channel instead of the raw socket.  Set by send_internal_conn_mgr
        when streaming=true; cleared by clearStreamingChannel().
    */
    QoreChannel* streaming_recv_channel = nullptr;

    //! The Content-Type used to decode the body received from streaming_recv_channel
    std::string streaming_content_type;

    //! The trailer fields of the response received from streaming_recv_channel, given with its end (qore#6811)
    /** Set when the end of the response is received, which can come with its last body data, and given by the read
        that reports the end of the body; released by clearStreamingChannel()
    */
    QoreHashNode* streaming_trailers = nullptr;

    //! The data of the response body received from streaming_recv_channel that no read has returned yet
    /** The data that came in one event with the response header (qore#9718), or the data that a read of the whole body
        received before it timed out (qore#8991); the next read from the channel returns it first.  nullptr if there is
        none; released by clearStreamingChannel()
    */
    BinaryNode* streaming_pending_body = nullptr;

    //! Active conn_mgr-backed HTTP/2 extended CONNECT stream state.
    HttpClientConnectionBase* h2_connect_conn = nullptr;
    QoreChannel* h2_connect_channel = nullptr;
    int32_t h2_connect_stream_id = 0;
    bool h2_connect_stream_closed = false;
    //! The tunnel data that came in one event with the response header; the next read of the tunnel returns it first
    //! (qore#9718)
    BinaryNode* h2_connect_pending = nullptr;

    //! Active conn_mgr-backed HTTP/3 extended CONNECT stream state.
    HttpClientConnectionBase* h3_connect_conn = nullptr;
    QoreChannel* h3_connect_channel = nullptr;
    int64_t h3_connect_stream_id = 0;
    bool h3_connect_stream_closed = false;
    //! The tunnel data that came in one event with the response header; the next read of the tunnel returns it first
    //! (qore#9718)
    BinaryNode* h3_connect_pending = nullptr;

    //! Data received on the streaming channel that has not been processed yet
    std::string sse_recv_buffer;
    //! The decoder of a compressed server-sent event stream, kept across reads
    std::unique_ptr<StreamDecoder> sse_decoder;
    //! Splits the server-sent event stream into events
    SseEventFramer sse_framer;

    //! Sets up the decoder of the server-sent event stream; called with priv->m held
    /** @param alg the decompression algorithm, or nullptr if the stream is not compressed
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int setupSseDecoder(const char* alg, ExceptionSink* xsink) {
        if (!alg) {
            sse_decoder.reset();
            return 0;
        }
        if (sse_decoder && sse_decoder->getAlgorithm() == alg) {
            return 0;
        }
        std::unique_ptr<StreamDecoder> decoder(new StreamDecoder(alg, xsink));
        if (*xsink) {
            return -1;
        }
        sse_decoder = std::move(decoder);
        return 0;
    }

    //! Processes received server-sent event data until an event is complete; called with priv->m held
    /** @param event_text receives a complete event
        @param max_event_size the maximum size of an event in bytes; <= 0 means no limit
        @param xsink exception sink

        @return 1 if an event is complete, 0 if more data is needed, -1 if an exception was raised
    */
    DLLLOCAL int processSseData(std::string& event_text, int64 max_event_size, ExceptionSink* xsink) {
        if (sse_decoder && !sse_recv_buffer.empty()) {
            sse_decoder->feed(sse_recv_buffer.data(), sse_recv_buffer.size());
            sse_recv_buffer.clear();
        }
        size_t pos = 0;
        int rc = 0;
        while (true) {
            int c;
            if (sse_decoder) {
                c = sse_decoder->next(xsink);
                if (c == -2) {
                    rc = -1;
                    break;
                }
                if (c == -1) {
                    break;
                }
            } else {
                if (pos == sse_recv_buffer.size()) {
                    break;
                }
                c = static_cast<unsigned char>(sse_recv_buffer[pos++]);
            }
            if (sse_framer.add(static_cast<char>(c))) {
                event_text = sse_framer.take();
                rc = 1;
                break;
            }
            if (max_event_size > 0 && static_cast<int64>(sse_framer.size()) > max_event_size) {
                xsink->raiseException("SSE-EVENT-TOO-LARGE", "the server-sent event exceeds the maximum event size "
                    "of %lld bytes", static_cast<long long>(max_event_size));
                rc = -1;
                break;
            }
        }
        if (pos) {
            sse_recv_buffer.erase(0, pos);
        }
        return rc;
    }

    //! Returns true if received server-sent event data has not been processed yet; called with priv->m held
    DLLLOCAL bool hasSseData() const {
        return !sse_recv_buffer.empty() || (sse_decoder && sse_decoder->hasData());
    }

    //! Returns true if a request whose connection was closed before a response was received can be repeated
    /** @param meth the HTTP method
        @param conn_reused true if the connection had been used before
        @param retried true if the request has already been repeated
    */
    DLLLOCAL static bool canRepeatOnNewConnection(const char* meth, bool conn_reused, bool retried) {
        return conn_reused && !retried && qore_http_manager_ops::isIdempotentMethod(meth);
    }

    //! Returns the Proxy-Authorization value for the connection manager, or an empty string if not needed
    /** @param proxy the request's copy of the client's proxy URL (see ClientUrlSnapshot; qore#9509)
    */
    DLLLOCAL static std::string getConnMgrProxyAuthorization(const con_info& proxy) {
        if (!proxy.has_url() || proxy.username.empty()) {
            return std::string();
        }
        QoreString creds;
        creds.sprintf("%s:%s", proxy.username.c_str(), proxy.password.c_str());
        QoreString rv("Basic ");
        rv.concatBase64(&creds);
        return rv.c_str();
    }

    //! Returns the proxy URL for the connection manager, or an empty string if none
    /** @param proxy the request's copy of the client's proxy URL (see ClientUrlSnapshot; qore#9509)
    */
    //! Returns true if the proxy URL that getConnMgrProxyUrl() writes for the proxy host is read back with that host
    /** The host is written in brackets if it is an IPv6 address, else as given; one written as given is read back
        only if it has no '/', '?', '#', '@' and ':', each of which ends or splits the authority for the parser of
        the connection manager (qore#8827)
    */
    DLLLOCAL static bool proxyHostReadBack(const std::string& host) {
        std::string url_host;
        q_url_append_host_value(url_host, host.c_str(), host.size());
        if (!url_host.empty() && url_host[0] == '[') {
            return true;
        }
        return url_host.find_first_of("/?#@:") == std::string::npos;
    }

    DLLLOCAL static std::string getConnMgrProxyUrl(const con_info& proxy) {
        if (!proxy.has_url()) {
            return std::string();
        }

        // an IPv6 address literal is given in brackets (RFC 3986 section 3.2.2; qore#8645), with its zone after the
        // RFC 6874 delimiter "%25", so that the proxy URL parser of the connection manager gives the host back: a zone
        // that starts with "25" written after a single '%' would be read with that delimiter (qore#8789)
        std::string rv(proxy.ssl ? "https://" : "http://");
        // an IPv6 host in brackets (a "socket=" host in brackets) is written the same way; a host that the writer
        // cannot give in a URL that is read back is written as given, with the bytes of an invalid zone
        // percent-encoded, and the proxy URL parser of the connection manager refuses the URL with an exception
        q_url_append_host_value(rv, proxy.host.c_str(), proxy.host.size());
        rv += ':';
        rv += std::to_string(proxy.port);
        return rv;
    }

    //! Returns the connection manager, creating it lazily if needed.
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getConnMgrIfPresent() const {
        std::lock_guard<std::mutex> lk(conn_mgr_lock);
        return conn_mgr;
    }

    //! Returns true if a user-initiated reset of the client's managers (disconnect(), setProxyURL(), clearProxyURL(),
    //! or the deletion of the client; see resetConnMgr()) closed the manager of a request
    /** @param disconnect_gen the number of user resets when the request got its manager (see getConnMgr())

        A request with an older copy of the client's settings makes a manager of its own after the reset that changed
        them and records the number after it, so its errors are its own (qore#9509).
    */
    DLLLOCAL bool userDisconnectedSince(uint64_t disconnect_gen) const {
        assert(disconnect_gen != NoDisconnectGen);
        return user_disconnect_gen.load(std::memory_order_acquire) != disconnect_gen;
    }

    //! The value of a request's number of user resets before it is recorded
    static constexpr uint64_t NoDisconnectGen = UINT64_MAX;

    //! Detaches the connection manager; a new one is created on the next request
    /** @param old_xo_mgr output: the managers derived from it (see HttpDerivedConnMgrs), if any, which the caller
        retires and closes with closeDetachedXoConnMgr() once the lock of the client's socket is released (qore#9201)
        @param user_reset true for a user reset (resetConnMgr()), which increases @ref user_disconnect_gen
    */
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> detachConnMgr(HttpDerivedConnMgrs& old_xo_mgr,
            bool user_reset = false) {
        std::lock_guard<std::mutex> lk(conn_mgr_lock);
        if (user_reset) {
            // with the lock held, so that a request that gets one of the managers detached here records the number
            // before this reset, and one that gets a later manager the number after it (qore#9509, qore#9663)
            user_disconnect_gen.fetch_add(1, std::memory_order_acq_rel);
        }
        std::shared_ptr<HttpClientConnectionManagerBase> old_mgr = std::move(conn_mgr);
        conn_mgr.reset();
        old_xo_mgr = takeCrossOriginConnMgrLocked();
        // a fallback from an upgrade made before does not change the state that follows (qore#9509)
        ++h3_upgrade_epoch;
        return old_mgr;
    }

    //! Retires and closes the detached managers derived from the client's manager (qore#9201, qore#9281)
    /** Retired first, so that no request acquires a connection from them any more; must not be called with priv->m
        held, nor on the async I/O thread
    */
    DLLLOCAL static void closeDetachedXoConnMgr(const HttpDerivedConnMgrs& old_xo_mgr) {
        for (const std::shared_ptr<HttpClientConnectionManagerBase>* m : {&old_xo_mgr.xo, &old_xo_mgr.ret}) {
            if (*m) {
                qore_http_manager_ops(m->get()).retire();
                closeDetachedConnMgr(*m);
            }
        }
        for (const StaleConnMgr& entry : old_xo_mgr.stale) {
            if (entry.mgr) {
                qore_http_manager_ops(entry.mgr.get()).retire();
                closeDetachedConnMgr(entry.mgr);
            }
        }
    }

    //! The managers that a request takes from the client to retire them (qore#7741)
    /** They are added to @ref retired_mgrs with @ref conn_mgr_lock held, in the section that takes them from the
        client, and retired by finish() after that lock is released, as a retirement closes connections.  A
        disconnect, which looks at the client's managers first and at the retired ones second, so finds each of them
        in one of the two at any time (qore#9663).

        Declared before the section that takes the managers, so that they are also retired, with no lock held, when the
        caller leaves early with an exception.
    */
    class ConnMgrRetirement {
    public:
        DLLLOCAL explicit ConnMgrRetirement(qore_httpclient_priv& client) : client(client) {
        }

        ConnMgrRetirement(const ConnMgrRetirement&) = delete;
        ConnMgrRetirement& operator=(const ConnMgrRetirement&) = delete;

        DLLLOCAL ~ConnMgrRetirement() {
            // managers are left only if the caller did not get to finish(), or if that failed
            while (!mgrs.empty()) {
                try {
                    finish();
                } catch (const std::bad_alloc&) {
                    // the manager stays in the list of the client, which closes it when it is disconnected or deleted
                }
            }
        }

        //! Takes the client's current manager and those derived from it (not in-use stale_conn_mgrs); called with
        //! conn_mgr_lock held (qore#9674)
        /** Nothing is changed if memory cannot be allocated (std::bad_alloc) */
        DLLLOCAL void takeCurrentLocked() {
            std::lock_guard<std::mutex> lk(client.retired_lock);
            reserveLocked(3);
            // no memory is allocated from here on
            takeLocked(client.conn_mgr);
            HttpDerivedConnMgrs derived = client.takeCrossOriginConnMgrLocked(false);
            takeLocked(derived.xo);
            takeLocked(derived.ret);
        }

        //! Takes the managers of older settings that no request holds any more (see @ref stale_conn_mgrs; qore#9509)
        /** Called with conn_mgr_lock held; nothing is changed if memory cannot be allocated (std::bad_alloc) */
        DLLLOCAL void takeUnusedStaleLocked() {
            if (client.stale_conn_mgrs.empty()) {
                return;
            }
            std::lock_guard<std::mutex> lk(client.retired_lock);
            reserveLocked(client.stale_conn_mgrs.size());
            // no memory is allocated from here on
            for (auto i = client.stale_conn_mgrs.begin(); i != client.stale_conn_mgrs.end();) {
                if (i->mgr.use_count() == 1) {
                    takeLocked(i->mgr);
                    i = client.stale_conn_mgrs.erase(i);
                } else {
                    ++i;
                }
            }
        }

        //! Retires the managers taken, and releases the retired ones whose connections have closed
        /** Must not be called with conn_mgr_lock or priv->m held, nor on the async I/O thread.  A manager that a
            disconnect has closed meanwhile is shut down already, and its retirement does nothing.
        */
        DLLLOCAL void finish() {
#ifdef DEBUG
            if (!mgrs.empty()) {
                // tests disconnect the client here, while the managers are taken from it and not retired yet
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::ConnMgrRetire, nullptr);
            }
#endif
            while (!mgrs.empty()) {
                std::shared_ptr<HttpClientConnectionManagerBase> mgr = std::move(mgrs.back());
                mgrs.pop_back();
                qore_http_manager_ops(mgr.get()).retire();
#ifdef DEBUG
                if (!mgrs.empty()) {
                    // tests hold here after the first manager (e.g. xo_conn_mgr) is retired and before conn_mgr is
                    // retired (qore#9674)
                    qore_dbg_http_hold(QoreDbgHttpHoldPoint::ConnMgrRetireAfterFirst, nullptr);
                }
#endif
            }
            client.reapRetiredConnMgrs();
        }

    private:
        qore_httpclient_priv& client;
        std::vector<std::shared_ptr<HttpClientConnectionManagerBase>> mgrs;

        //! Reserves the memory for @p n more managers here and in the list of the client; called with retired_lock held
        DLLLOCAL void reserveLocked(size_t n) {
            mgrs.reserve(mgrs.size() + n);
            client.retired_mgrs.reserve(client.retired_mgrs.size() + n);
        }

        //! Moves a manager, if there is one, to the retired ones; called with both locks held, after reserveLocked()
        DLLLOCAL void takeLocked(std::shared_ptr<HttpClientConnectionManagerBase>& mgr) {
            if (!mgr) {
                return;
            }
            mgrs.push_back(mgr);
            client.retired_mgrs.push_back(std::move(mgr));
            mgr.reset();
            client.retired_count.store(client.retired_mgrs.size(), std::memory_order_release);
        }
    };

    //! Detaches the managers derived from the client's manager, if any; called with conn_mgr_lock held (qore#9201,
    //! qore#9281)
    DLLLOCAL HttpDerivedConnMgrs takeCrossOriginConnMgrLocked(bool include_stale = true) {
        HttpDerivedConnMgrs rv;
        rv.xo = std::move(xo_conn_mgr);
        xo_conn_mgr.reset();
        xo_conn_mgr_base.reset();
        rv.ret = std::move(ret_conn_mgr);
        ret_conn_mgr.reset();
        ret_conn_mgr_base.reset();
        if (include_stale) {
            rv.stale.swap(stale_conn_mgrs);
        }
        return rv;
    }

    //! Returns the connection manager for a request that a redirect sends to another origin than the original one
    //! or that selects another origin than the client's (sendUrl(); qore#9281)
    /** A manager whose TLS settings are bound to the origin of the requests (an opt-out of the verification of the
        server, a pinned certificate, or a client certificate or key; see tls_options_bound_to_origin()) has a
        manager of its own for such requests, made with the same settings except those (see
        set_cross_origin_tls_options()): it is created on first use and kept as long as \a base is the manager it
        was made for, so that a connection made with the settings of the original origin is never used for another
        one.  Client credentials supplied as objects with the origins they may be presented at are kept, as a
        redirect to an origin that is not in that list is refused for them.  Otherwise \a base is returned.

        A request whose manager \a base is no longer the client's (it was replaced or detached meanwhile) gets
        \c HTTPCLIENT-SHUTDOWN, as an acquire on that manager does, so that a blocking request repeats on the
        client's current manager (see send_internal_conn_mgr()).  A request whose copy of the client's settings is
        older than the client's manager has a manager of its own (see getConnMgr(), @ref stale_conn_mgrs): its
        derived manager is made in the same way and kept with it, not installed (qore#9509).

        Takes conn_mgr_lock and may create a connection manager (and retire none: the manager for redirects to
        other origins is cleared with the client's manager), so it must not be called with conn_mgr_lock held; the
        blocking path calls it in send_internal_conn_mgr(), and a poll operation from its redirect task, without
        op_lock (qore#9201)

        With \a return_to_client_origin, returns instead the manager for a request to the client's origin that a
        redirect chain started at another origin leads back to: one with the client's settings without its client
        certificate and key, which keeps the pinned certificate and the verification settings of the client's origin,
        or \a base if it has neither (see HttpRedirectChain::isReturnToClientOrigin(); qore#9281)
    */
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getCrossOriginConnMgr(
            const std::shared_ptr<HttpClientConnectionManagerBase>& base, ExceptionSink* xsink,
            bool return_to_client_origin = false) {
        bool keep_client_credentials = (bool)owned_origin;
        if (return_to_client_origin) {
            const HttpClientConnectionManagerBase::Options& base_opts = base->getOptions();
            if (!base_opts.client_cert && !base_opts.client_key) {
                return base;
            }
        } else if (!tls_options_bound_to_origin(base->getOptions(), keep_client_credentials)) {
            return base;
        }
        std::shared_ptr<HttpClientConnectionManagerBase>& slot = return_to_client_origin ? ret_conn_mgr : xo_conn_mgr;
        std::weak_ptr<HttpClientConnectionManagerBase>& slot_base = return_to_client_origin
            ? ret_conn_mgr_base
            : xo_conn_mgr_base;
        std::shared_ptr<HttpClientConnectionManagerBase> rv;
        {
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            // a request whose copy of the client's settings is older than the client's manager has a manager of its
            // own (see getConnMgr()): the derived manager is made for it in the same way, kept with it and closed
            // with it (qore#9509)
            bool stale_base = conn_mgr != base
                && std::any_of(stale_conn_mgrs.begin(), stale_conn_mgrs.end(),
                    [&](const StaleConnMgr& e) { return e.mgr == base; });
            // a request on a manager that the client has replaced or detached fails as an acquire on that manager
            // does; the manager of the redirects to other origins of the client's current manager is neither
            // installed nor retired for it
            if (conn_mgr != base && !stale_base) {
                xsink->raiseException("HTTPCLIENT-SHUTDOWN", "the connection manager of the request has been "
                    "replaced or closed; cannot follow the redirect to another origin");
                return nullptr;
            }
            if (!stale_base && slot && slot_base.lock() == base) {
                return slot;
            }
            // the manager is cleared with the client's manager whenever that changes (getConnMgr(),
            // replaceConnMgrIf(), detachConnMgr()), so a manager here was made for \a base
            assert(stale_base || !slot);
            HttpClientConnectionManagerBase::Options opts = base->getOptions();
            if (return_to_client_origin) {
                // the client's settings for its origin, without its client certificate and key (qore#9281)
                opts.client_cert = nullptr;
                opts.client_key = nullptr;
            } else {
                set_cross_origin_tls_options(opts, keep_client_credentials);
            }
            std::shared_ptr<HttpClientConnectionManagerBase> new_mgr(
                new HttpClientConnectionManagerBase(opts, xsink));
            if (*xsink) {
                return nullptr;
            }
            if (stale_base) {
                stale_conn_mgrs.push_back(StaleConnMgr{new_mgr, 0, 0, true});
                return new_mgr;
            }
            slot = std::move(new_mgr);
            slot_base = base;
            rv = slot;
        }
        return rv;
    }

    //! Returns an immune stale_conn_mgrs replacement for a poll redirect whose origin manager was retired by an
    //! option change (not a user disconnect), preserving \a base's options without touching the client's current
    //! conn_mgr or xo_conn_mgr (qore#9674)
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getRedirectRetryConnMgr(
            const std::shared_ptr<HttpClientConnectionManagerBase>& base, uint64_t disconnect_gen,
            ExceptionSink* xsink) {
        std::lock_guard<std::mutex> lk(conn_mgr_lock);
        if (userDisconnectedSince(disconnect_gen) || conn_mgr == base) {
            return nullptr;
        }
        if (std::any_of(stale_conn_mgrs.begin(), stale_conn_mgrs.end(),
                [&](const StaleConnMgr& e) { return e.mgr == base; })) {
            return nullptr;
        }
        std::shared_ptr<HttpClientConnectionManagerBase> new_mgr(
            new HttpClientConnectionManagerBase(base->getOptions(), xsink));
        if (*xsink) {
            return nullptr;
        }
        stale_conn_mgrs.push_back(StaleConnMgr{new_mgr, 0, 0, true});
        return new_mgr;
    }

#ifdef DEBUG
    //! Debug-only: returns the current number of entries in stale_conn_mgrs after reaping unused ones (qore#9674)
    DLLLOCAL size_t debugGetStaleConnMgrCount() {
        ConnMgrRetirement retirement(*this);
        size_t count;
        {
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            retirement.takeUnusedStaleLocked();
            count = stale_conn_mgrs.size();
        }
        retirement.finish();
        return count;
    }
#endif

    //! Returns true if a connection acquisition failed because another thread replaced and retired \a mgr_holder
    //! before anything was sent (qore#9674)
    /** Ends by progress, not a fixed count: never retries when pinned, when the user disconnected since
        \a disconnect_gen, when \a mgr_is_own is true (a stale_conn_mgrs manager is immune to option changes and
        can only be shut down by user disconnect or client destruction), when \a mgr_holder is still the current
        conn_mgr, when the manager is not actually shut down (unless \a xo_lookup is true, where getCrossOriginConnMgr
        saw \a mgr_holder detached from conn_mgr before finish() ran), when the thread is cancelled, or when
        \a request_deadline_us (if > 0) has expired.  Sets \a force_own_mgr on the second retry (same-generation
        replacement) so the next attempt uses an immune stale_conn_mgrs manager.
    */
    DLLLOCAL bool shouldRetryOnRetiredMgr(ExceptionSink* xsink, const HttpConnectionPin* pin,
            const std::shared_ptr<HttpClientConnectionManagerBase>& mgr_holder, bool mgr_is_own,
            uint64_t disconnect_gen, int64 request_deadline_us,
            bool& retried_same_gen, bool& force_own_mgr, bool xo_lookup = false,
            const std::shared_ptr<HttpClientConnectionManagerBase>& active_mgr = nullptr) {
        if (!*xsink || pin || mgr_is_own || userDisconnectedSince(disconnect_gen)
                || getConnMgrIfPresent() == mgr_holder) {
            return false;
        }
        // Direct manager shutdown state check on the manager actually used (xo_mgr_holder when set, else mgr_holder):
        // a non-shutdown manager cannot have raised an acquire-phase shutdown, so callback exceptions or unrelated
        // errors can never trigger a retry (qore#9674)
        const std::shared_ptr<HttpClientConnectionManagerBase>& check_mgr = active_mgr ? active_mgr : mgr_holder;
        if (!xo_lookup && !qore_http_manager_ops(check_mgr.get()).isShutdown()) {
            return false;
        }
        QoreStringValueHelper err(xsink->getExceptionErr());
        if (strcmp(err->c_str(), "HTTPCLIENT-SHUTDOWN")) {
            return false;
        }
        if (qore_check_cancel(nullptr, "HTTPClient acquire")) {
            xsink->clear();
            qore_check_cancel(xsink, "HTTPClient acquire");
            return false;
        }
        if (request_deadline_us > 0 && request_deadline_us - q_get_monotonic_us() < 1000) {
            return false;
        }
        if (retried_same_gen) {
            force_own_mgr = true;
        } else {
            retried_same_gen = true;
        }
        xsink->clear();
        return true;
    }

    //! Closes all connections of a detached connection manager
    /** Closing a connection waits for the async I/O thread, which may need to lock this client's socket to close
        it, so this must never be called with priv->m held.
    */
    DLLLOCAL static void closeDetachedConnMgr(const std::shared_ptr<HttpClientConnectionManagerBase>& old_mgr) {
        if (old_mgr) {
            ExceptionSink xsink;
            old_mgr->closeAll(&xsink);
            xsink.clear();
        }
    }

    //! Releases the retired managers whose connections have closed (qore#7741)
    /** They stay in the list while they are reaped, so that a disconnect meanwhile closes them; one that is in the list
        and not retired yet (see ConnMgrRetirement) stays there, as a request can still open a connection with it.  Must
        not be called with priv->m held, nor on the async I/O thread
    */
    DLLLOCAL void reapRetiredConnMgrs() {
        if (!retired_count.load(std::memory_order_acquire)) {
            return;
        }
        std::vector<std::shared_ptr<HttpClientConnectionManagerBase>> retired;
        {
            std::lock_guard<std::mutex> lk(retired_lock);
            retired = retired_mgrs;
        }
        std::vector<HttpClientConnectionManagerBase*> done;
        for (auto& mgr : retired) {
            if (qore_http_manager_ops(mgr.get()).reapRetired()) {
                done.push_back(mgr.get());
            }
        }
        if (!done.empty()) {
            std::lock_guard<std::mutex> lk(retired_lock);
            for (auto i = retired_mgrs.begin(); i != retired_mgrs.end();) {
                if (std::find(done.begin(), done.end(), i->get()) != done.end()) {
                    i = retired_mgrs.erase(i);
                } else {
                    ++i;
                }
            }
            retired_count.store(retired_mgrs.size(), std::memory_order_release);
        }
        // the managers released here are destroyed outside the lock, with their connections all closed
    }

    //! Closes the connection managers that the client has retired (a disconnect of the client)
    DLLLOCAL void closeRetiredConnMgrs() {
        std::vector<std::shared_ptr<HttpClientConnectionManagerBase>> retired;
        {
            std::lock_guard<std::mutex> lk(retired_lock);
            retired.swap(retired_mgrs);
            retired_count.store(0, std::memory_order_release);
        }
        for (auto& mgr : retired) {
            closeDetachedConnMgr(mgr);
        }
    }

    //! Replaces the connection manager for a change of protocol if it is still \a expected, the one that the request
    //! that decides the change used; returns true if it was replaced (qore#7741)
    /** The change is made as one decision with the protocol state, so that two requests that decide a change at the
        same time make one; the old manager is retired, so that the requests of other threads in progress on it
        complete.

        An upgrade to HTTP/3 is refused for a request whose copy of the client's settings is older than the client's
        settings: the Alt-Svc advertisement that it found is one of the origin of its copy (qore#9509).  A change to
        the HTTP/1.1 or HTTP/2 of the client is not: it only replaces the manager that the request used, if it is
        still the client's, and the client's next manager is made from a copy of its current settings (see
        getConnMgr()).  The request that made an upgrade falls back from it with fallbackFromUpgrade(), as the
        manager that it then uses may not be the client's (see getConnMgr()).

        @param expected the manager that the request used (nullptr if there was none)
        @param h3 true for HTTP/3 (an upgrade), false for the HTTP/1.1 or HTTP/2 of the client
        @param settings_gen the generation of the client's settings that the request's copy was taken at (see
        ClientUrlSnapshot::settings_gen); used only for an upgrade
        @param upgrade_epoch output for an upgrade made: its number, for fallbackFromUpgrade()
    */
    DLLLOCAL bool replaceConnMgrIf(const std::shared_ptr<HttpClientConnectionManagerBase>& expected, bool h3,
            uint64_t settings_gen, uint64_t* upgrade_epoch = nullptr) {
        ConnMgrRetirement retirement(*this);
        {
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            if (conn_mgr != expected
                    || (h3 && this->settings_gen.load(std::memory_order_acquire) != settings_gen)) {
                return false;
            }
            retirement.takeCurrentLocked();
            http3_active = h3;
            if (h3) {
                http2_active = false;
                last_url_protocol = 0;
            }
            // an upgrade gets a new number, and a change back to HTTP/1.1 or HTTP/2 ends the one made before, so that
            // its fallback does not change the state that follows (qore#9509)
            ++h3_upgrade_epoch;
            if (h3 && upgrade_epoch) {
                *upgrade_epoch = h3_upgrade_epoch;
            }
        }
        retirement.finish();
        return true;
    }

    //! Falls back from the HTTP/3 of an upgrade made with replaceConnMgrIf() to the HTTP/1.1 or HTTP/2 of the client;
    //! returns true if it did (qore#9509)
    /** Made by the request that made the upgrade when HTTP/3 fails, as long as the client is on the HTTP/3 of that
        upgrade (a reset of the client with detachConnMgr() or a change back with replaceConnMgrIf() ends it): the
        client's manager then, if any, is an HTTP/3 one that follows from it (made by this request or by another
        one), and is replaced and retired, so that the requests in progress on it complete.  The manager that
        the request used is not compared with the client's: a request whose copy of the client's settings became
        older than them after the upgrade uses one of its own (see getConnMgr()), and the client would otherwise stay
        on HTTP/3.  Nothing is changed if the client fell back meanwhile, made another upgrade, or was reset (by
        disconnect() or setProxyURL(), which increase the number).

        @param upgrade_epoch the number of the upgrade, as returned by replaceConnMgrIf()
    */
    DLLLOCAL bool fallbackFromUpgrade(uint64_t upgrade_epoch) {
        ConnMgrRetirement retirement(*this);
        {
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            if (h3_upgrade_epoch != upgrade_epoch || !http3_active.load(std::memory_order_acquire)) {
                return false;
            }
            retirement.takeCurrentLocked();
            http3_active = false;
        }
        retirement.finish();
        return true;
    }


    //! Returns the protocol a connection manager for this client is created with
    /** The protocol follows the client's configuration, so that one manager serves every request; a target that
        cannot use it is resolved to one it can use when its connection is created, which is the only place the
        target's transport is known (see HttpClientConnectionManagerBase::Options::protocol_required).

        H2C_DIRECT is also an H2 protocol (over plain TCP, the client sends the HTTP/2 preface on connect).
        REQUIRED with SSL negotiates h2 via ALPN; REQUIRED without SSL is equivalent to H2C_DIRECT.  AUTO over
        SSL uses NEGOTIATE (per-connect ALPN via NegotiatingHttpClientConnection).  The global mode override is
        checked here so that set_global_http2_mode("disabled") prevents H2 connections even for REQUIRED-mode
        clients (matching legacy connect).

        @param conn the request's copy of the client's URL (see ClientUrlSnapshot; qore#9509)
        @param required output: true if the protocol is a requirement rather than a preference

        @return the protocol for a new connection manager
    */
    DLLLOCAL HttpClientProtocol getConnMgrProtocol(const con_info& conn, bool& required) const {
        int global_mode = qore_global_http2_mode.load(std::memory_order_relaxed);
        bool lib_disabled = qore_check_option(QLO_DISABLE_HTTP2);
        bool h2_hard = (http2_mode == HTTP2_MODE_REQUIRED || http2_mode == HTTP2_MODE_H2C_DIRECT)
            && global_mode != HTTP2_MODE_DISABLED && !lib_disabled;
        bool h2_auto_ssl = http2_mode == HTTP2_MODE_AUTO && conn.ssl
            && global_mode != HTTP2_MODE_DISABLED && !lib_disabled;
        bool h3_required = http3_mode.load(std::memory_order_relaxed) == HTTP3_MODE_REQUIRED;

        required = false;
        if (conn.is_unix) {
            return HttpClientProtocol::H1;
        }
        if (h3_required || (http3_active && conn.ssl)) {
            // an HTTP/3 upgrade from an Alt-Svc advertisement is opportunistic; only the mode is a requirement
            required = h3_required;
            return HttpClientProtocol::H3;
        }
        if (h2_hard) {
            return HttpClientProtocol::H2;
        }
        if (h2_auto_ssl) {
            return HttpClientProtocol::NEGOTIATE;
        }
        return HttpClientProtocol::H1;
    }

    //! Returns the client's connection manager for a request, creating or replacing it if needed
    /** The manager returned has the proxy, the Proxy-Authorization value and the protocol that follow from the
        request's copy of the client's URL and proxy URL, so that a setProxyURL() in another thread meanwhile cannot
        give the request a manager that connects through one proxy with the credentials of another (qore#9509):
        - a client's manager made with the same values is returned
        - else, if the copy was taken at the client's current settings (\a settings_gen), the client's manager is
          made, or replaced by one made, with the values of the copy
        - else the copy is older than a change of the client's settings, and the request gets a manager of its own
          made with the values of its copy, which is not the client's: the request goes on with the settings that it
          started with, and the manager of the requests started later is not replaced; such a manager is retired and
          closed with the client's manager (see @ref stale_conn_mgrs)

        @param snap the request's copy of the client's settings (see ClientUrlSnapshot).  With a pin
        (ClientUrlSnapshot::pin), it is one of a request of a persistent client, which opens no connection: a change
        of the connect timeout or of the client's timeout, which the request applies itself, does not replace the
        manager and so does not close the client's connection, and a change of the maximum response body size or of
        the assumed encoding is applied to the connection here (qore#9677)
        @param xsink for exceptions
        @param client_locked true if the caller holds the client's lock (\c msock->m)
        @param disconnect_gen if not nullptr, set to the number of user resets of the client's managers when the
        manager returned was got (see userDisconnectedSince(); qore#9509)

        @return the manager, or nullptr if an exception was raised
    */
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getConnMgr(const ClientUrlSnapshot& snap,
            ExceptionSink* xsink, bool client_locked = false, uint64_t* disconnect_gen = nullptr,
            bool force_own_mgr = false, bool* out_own_mgr = nullptr) {
        const con_info& conn = snap.conn;
        const con_info& proxy = snap.proxy;
        uint64_t settings_gen = snap.settings_gen;
        // a request of a persistent client (see snap above; qore#9677)
        const bool pinned = (bool)snap.pin;
        // the proxy settings of the manager come from the request's copy only, never from the client's current
        // settings, which another thread can change at any time (qore#9509)
        // the proxy is the host and the port that the proxy URL was read with in the URL parse mode of the caller that
        // set it, as parse_url() reads them; a host that no proxy URL can give (ex: "127.0.0.1:8080#", which the
        // compatibility reading takes from "http://127.0.0.1:8080#:3128") is not written in one, as the parser of
        // the connection manager would read another host or port from it (qore#8827)
        if (proxy.has_url() && !proxy.is_unix && !proxyHostReadBack(proxy.host)) {
            xsink->raiseException("HTTPCLIENT-OPTION-ERROR", "the host of the proxy URL cannot be used for a proxy: "
                "it has a character that ends or splits the authority of a URL ('/', '?', '#', '@' or a ':' outside an "
                "IPv6 address)");
            return nullptr;
        }
        std::string proxy_url = getConnMgrProxyUrl(proxy);
#ifdef DEBUG
        if (!client_locked) {
            debugSetProxyUrlAt(QoreHttpClientDrainDebug::PROXY_POINT_CONN_MGR);
            // tests hold a request here, before it gets its manager (after the HTTP/3 upgrade decision of a request
            // that makes one), to change the client's settings in between (qore#9509)
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::ConnMgr, nullptr);
        }
#endif
        std::string proxy_authorization = getConnMgrProxyAuthorization(proxy);
        // a manager replaced with those derived from it (qore#9201, qore#9281), and the managers of older settings
        // that no request holds any more (qore#9509); retired below
        ConnMgrRetirement retirement(*this);
        std::shared_ptr<HttpClientConnectionManagerBase> rv;
        {
            // Check if SSL settings or the effective protocol changed since
            // the conn_mgr was created.  If so, reset so a fresh connection
            // is established with the new settings.  The global H2 mode can
            // change at runtime via set_global_http2_mode(); re-evaluate it.
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            // a user reset increases the number with this lock held when it detaches the managers, so the manager
            // returned is detached by a later reset only (qore#9509)
            if (disconnect_gen) {
                *disconnect_gen = user_disconnect_gen.load(std::memory_order_acquire);
            }
            // a manager of older settings is handed out only here and by getCrossOriginConnMgr(), with this lock
            // held, so one that only the list holds has no request left: it is retired, which closes its idle
            // connections to the proxy of the older settings; not with the client's lock held, as a retirement
            // must not be (qore#9509)
            if (!client_locked) {
                retirement.takeUnusedStaleLocked();
            }
            // a change of the client's settings increases the generation before it detaches the client's manager
            // with this lock held: a copy of the current generation here is not older than the client's manager
            bool stale_copy = this->settings_gen.load(std::memory_order_acquire) != settings_gen
                || msock->socket->priv->tls_settings_gen.load(std::memory_order_acquire) != snap.tls_settings_gen;
            // true if the request gets a manager of its own (see above)
            bool own_mgr = force_own_mgr;
            // true if a manager was made with other settings than the request's snapshot
            auto differs = [&](const HttpClientConnectionManagerBase::Options& opts) -> bool {
                // Recompute the effective protocol
                bool want_required;
                HttpClientProtocol want_proto = getConnMgrProtocol(conn, want_required);
                return opts.protocol != want_proto
                        || opts.protocol_required != want_required
                        || opts.proxy_url != proxy_url
                        || opts.proxy_authorization != proxy_authorization
                        || (!pinned && (opts.connect_timeout_ms != snap.connect_timeout_ms
                            || opts.request_timeout_ms != snap.timeout
                            || opts.max_response_body_size != snap.max_response_body_size
                            || opts.assumed_encoding != snap.assumed_encoding
                            || (conn_mgr_adjusted && conn_mgr && &opts == &conn_mgr->getOptions())))
                        || opts.ssl_verify_mode != snap.ssl_verify_mode
                        || opts.accept_all_certs != snap.accept_all_certs
                        || opts.ssl_ca_file != snap.ssl_ca_file
                        || opts.ssl_ca_path != snap.ssl_ca_path
                        || opts.ssl_trust_store != snap.ssl_trust_store.get()
                        || opts.ssl_pinned_cert_der != snap.ssl_pinned_cert_der
                        || opts.client_cert != snap.client_cert.get()
                        || opts.client_key != snap.client_key.get();
            };
            if (!own_mgr) {
                if (conn_mgr) {
                    if (differs(conn_mgr->getOptions())) {
                        if (stale_copy) {
                            own_mgr = true;
                        } else {
                            retirement.takeCurrentLocked();
                        }
                    }
                } else if (stale_copy) {
                    own_mgr = true;
                }
            }
            if (out_own_mgr) {
                *out_own_mgr = own_mgr;
            }
            if (own_mgr) {
                // only requests of the exact same older generation share a stale manager (qore#9509, qore#9674)
                for (const StaleConnMgr& entry : stale_conn_mgrs) {
                    if (!entry.derived && entry.settings_gen == settings_gen
                            && entry.tls_settings_gen == snap.tls_settings_gen
                            && !differs(entry.mgr->getOptions())) {
                        rv = entry.mgr;
                        break;
                    }
                }
            }
            if (rv) {
                // a manager of the request's older settings exists already
            } else if (!conn_mgr || own_mgr) {
                HttpClientConnectionManagerBase::Options opts;
                // Derive protocol from the HTTPClient's mode settings.
                // HTTP2_MODE_AUTO over SSL maps to HttpClientProtocol::
                // NEGOTIATE — the conn_mgr's NegotiatingHttpClientConnection
                // path does per-connect ALPN over TLS and adopts the result
                // into a concrete H1/H2 connection (see
                // design/conn-mgr-alpn-negotiation.md).
                opts.protocol = getConnMgrProtocol(conn, opts.protocol_required);
                opts.connect_timeout_ms = snap.connect_timeout_ms;
                opts.request_timeout_ms = snap.timeout;
                opts.idle_timeout_ms = 60000;
                opts.max_response_body_size = snap.max_response_body_size;
                opts.assumed_encoding = snap.assumed_encoding;
                // SSL settings from the request's snapshot so one request uses one generation completely (qore#9674)
                // QORE_SSL_VERIFY_MODE_UNSET if not set: the connections follow the process-wide mode (qore#8721)
                opts.ssl_verify_mode = snap.ssl_verify_mode;
                opts.accept_all_certs = snap.accept_all_certs;
                opts.ssl_ca_file = snap.ssl_ca_file;
                opts.ssl_ca_path = snap.ssl_ca_path;
                opts.ssl_trust_store = snap.ssl_trust_store.get();
                // the certificate pinned for the server, if any (qore#8723)
                opts.ssl_pinned_cert_der = snap.ssl_pinned_cert_der;
                opts.client_cert = snap.client_cert.get();
                opts.client_key = snap.client_key.get();
                // the proxy of the request's copy (qore#9509)
                opts.proxy_url = proxy_url;
                opts.proxy_authorization = proxy_authorization;
#ifdef DEBUG
                // a test of max_age sets it with dbg_http_client_max_age() (#6150)
                opts.max_age_ms = QoreHttpClientDrainDebug::get().max_age_ms.load(std::memory_order_acquire);
                // a test of the idle timeout shortens it with dbg_http_client_idle_timeout() (#6184)
                if (int idle_ms = QoreHttpClientDrainDebug::get().idle_timeout_ms.load(std::memory_order_acquire)) {
                    opts.idle_timeout_ms = idle_ms;
                }
#endif
                std::shared_ptr<HttpClientConnectionManagerBase> new_mgr(
                    new HttpClientConnectionManagerBase(opts, xsink));
                if (*xsink) {
                    // the managers taken are retired when the lock is released
                    return nullptr;
                }
                if (own_mgr) {
                    // kept so that it is shared by the requests of the same older generation and closed with the
                    // client's manager; retired above once no request holds it (qore#9509, qore#9674)
                    stale_conn_mgrs.push_back(StaleConnMgr{new_mgr, settings_gen, snap.tls_settings_gen, false});
                    rv = std::move(new_mgr);
                } else {
                    conn_mgr = std::move(new_mgr);
                    conn_mgr_adjusted = false;
                    // Mirror the manager's effective protocol to the
                    // legacy-style @c http2_active / @c http3_active flags so
                    // @c isHttp2Active() / @c isHttp3Active() report correctly
                    // for conn_mgr-routed clients (issue 1.5a).  The manager's
                    // fixed-protocol model guarantees every connection it creates
                    // uses @c opts.protocol — no per-connection variance on a
                    // given HTTPClient instance.
                    http2_active = (opts.protocol == HttpClientProtocol::H2);
                    last_url_protocol = 0;
                    http3_active = (opts.protocol == HttpClientProtocol::H3);
                }
            }
            if (!rv) {
                rv = conn_mgr;
            }
            // not with an older copy: the settings of a request started later stay
            if (pinned && !stale_copy) {
                const QoreEncoding* enc = snap.assumed_encoding;
                snap.pin->applyResponseSettings(snap.max_response_body_size, enc);
                const HttpClientConnectionManagerBase::Options& opts = rv->getOptions();
                if (opts.max_response_body_size != snap.max_response_body_size || opts.assumed_encoding != enc) {
                    conn_mgr_adjusted = true;
                }
            }
        }
        // the managers of older settings that no request holds any more are retired: their idle connections are
        // closed now, and they are released when all have closed (qore#9509)
        // a manager replaced for a change of the client's settings or protocol is retired, so that the requests of
        // other threads in progress on it complete; the retired managers whose connections have closed are released
        // (qore#7741)
        retirement.finish();
        return rv;
    }

    //! The connection that the client is pinned to with setPersistent(), if any (qore#9677)
    /** Set exactly while the client is persistent (@ref persistent_count is not 0), also after the connection has
        closed, so that a persistent client never sends on another connection; protected by the client's lock
    */
    std::shared_ptr<HttpConnectionPin> pin;
    //! The number of setPersistent() calls not undone by clearPersistent(); protected by the client's lock
    unsigned persistent_count = 0;

    int default_port = HTTPCLIENT_DEFAULT_PORT,
        max_redirects = HTTPCLIENT_DEFAULT_MAX_REDIRECTS;

    //! The maximum size in bytes of a response body received into memory, as received and decoded; 0 = no limit
    /** Never higher than max_response_body_size_limit; set it only with setMaxResponseBodySizeUnlocked()
    */
    int64 max_response_body_size = 0;

    //! The highest value that max_response_body_size can have; 0 = any; it is only ever lowered (qore#10305)
    int64 max_response_body_size_limit = 0;

    //! Sets the maximum response body size, at most to its limit
    /** @return true if the value changed
    */
    bool setMaxResponseBodySizeUnlocked(int64 size) {
        if (max_response_body_size_limit && (!size || size > max_response_body_size_limit)) {
            size = max_response_body_size_limit;
        }
        if (max_response_body_size == size) {
            return false;
        }
        max_response_body_size = size;
        return true;
    }

    //! Lowers the limit of the maximum response body size, and the maximum response body size to it
    /** @param limit the limit, which must be positive; a value higher than the current limit changes nothing

        @return true if the maximum response body size changed
    */
    bool limitMaxResponseBodySizeUnlocked(int64 limit) {
        assert(limit > 0);
        if (max_response_body_size_limit && max_response_body_size_limit <= limit) {
            return false;
        }
        max_response_body_size_limit = limit;
        return setMaxResponseBodySizeUnlocked(max_response_body_size);
    }

    std::string default_path;
    int timeout = HTTPCLIENT_DEFAULT_TIMEOUT;
    //! Copy-on-write default headers; replaced under msock->m on mutation so request snapshots share it lock-free (qore#9664)
    std::shared_ptr<const header_map_t> default_headers;
    static header_map_t& static_default_headers;

    //! Adds or updates a single default header using copy-on-write; caller must hold msock->m (or be in ctor)
    DLLLOCAL void setDefaultHeaderUnlocked(const char* header, const char* val) {
        auto next = default_headers ? std::make_shared<header_map_t>(*default_headers)
                                    : std::make_shared<header_map_t>();
        (*next)[header] = val;
        default_headers = std::move(next);
    }

    //! Adds a protocol entry using copy-on-write; caller must hold msock->m (or be in ctor)
    DLLLOCAL void addProtocolUnlocked(const char* prot, int val) {
        auto next = prot_map ? std::make_shared<prot_map_t>(*prot_map)
                             : std::make_shared<prot_map_t>();
        (*next)[prot] = val;
        prot_map = std::move(next);
    }
    //! Protects @ref sensitive_headers across concurrent requests and addSensitiveHeaders() calls
    mutable std::mutex sensitive_headers_lock;
    //! Lower-case names of additional sensitive headers bound to the client's origin, if any; replaced, never changed
    http_sensitive_header_set_t sensitive_headers;
    int connect_timeout_ms = HTTPCLIENT_DEFAULT_CONNECT_TIMEOUT;

    //! Returns the additional sensitive header names declared for the client when it is called
    /** The set is shared and never changed: a later declaration replaces it (see addSensitiveHeaderNames())
    */
    DLLLOCAL http_sensitive_header_set_t copySensitiveHeaders() const {
        std::lock_guard<std::mutex> lg(sensitive_headers_lock);
        return sensitive_headers;
    }

    //! Declares additional sensitive header names, given in lower case
    /** The set of the client is replaced with a new one if a name is new, so that the requests that took the set
        keep it unchanged
    */
    DLLLOCAL void addSensitiveHeaderNames(const std::vector<std::string>& names) {
        if (names.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lg(sensitive_headers_lock);
        std::shared_ptr<std::set<std::string>> new_set = sensitive_headers
            ? std::make_shared<std::set<std::string>>(*sensitive_headers)
            : std::make_shared<std::set<std::string>>();
        size_t size = new_set->size();
        new_set->insert(names.begin(), names.end());
        if (new_set->size() != size) {
            sensitive_headers = std::move(new_set);
        }
    }

    //! Validates and normalizes sensitive header names (a non-empty string or list of non-empty strings with no
    //! control characters)
    DLLLOCAL static int parseSensitiveHeaders(const QoreValue n, std::vector<std::string>& out,
            ExceptionSink* xsink) {
        auto add_one = [&](const QoreValue v) -> int {
            if (v.getType() != NT_STRING) {
                xsink->raiseException("SENSITIVE-HEADER-ERROR",
                    "a sensitive header name must be a non-empty string; got type '%s'", v.getTypeName());
                return -1;
            }
            // QoreStringDataHelper safely handles both heap QoreStringNode and inline short strings
            QoreStringDataHelper s(v);
            if (s.empty()) {
                xsink->raiseException("SENSITIVE-HEADER-ERROR",
                    "a sensitive header name must be a non-empty string");
                return -1;
            }
            // a header name never contains a control character such as NUL, CR, or LF (RFC 9110 section 5.1)
            for (size_t i = 0, e = s.size(); i < e; ++i) {
                unsigned char c = static_cast<unsigned char>(s.c_str()[i]);
                if (c < 0x20 || c == 0x7f) {
                    xsink->raiseException("SENSITIVE-HEADER-ERROR",
                        "a sensitive header name must not contain control characters; found character code %d "
                        "at offset %d", static_cast<int>(c), static_cast<int>(i));
                    return -1;
                }
            }
            out.push_back(lower_header_name(s.c_str(), s.size()));
            return 0;
        };
        if (n.getType() == NT_LIST) {
            ConstListIterator li(n.get<const QoreListNode>());
            while (li.next()) {
                if (add_one(li.getValue())) {
                    return -1;
                }
            }
            return 0;
        }
        return add_one(n);
    }

    method_map_t additional_methods_map;

    // characters subject to percent encoding by Qore
    typedef std::map<char, const char*> pct_encoding_map_t;
    static pct_encoding_map_t& pct_encoding_map;

    // any local map for this object for additional characters to encode
    typedef std::set<char> pct_encoding_set_t;
    pct_encoding_set_t local_pct_encoding_set;

    DLLLOCAL qore_httpclient_priv(my_socket_priv* ms) :
            msock(ms),
            // the events of the client's requests report the identity of the client's own socket
            event_sink(new HttpClientEventSink(ms->socket->priv->getObjectIDForEvents())),
            connection(HTTPCLIENT_DEFAULT_PORT) {
        assert(ms);
        // setup protocol map
        auto pm = std::make_shared<prot_map_t>();
        (*pm)["http"] = make_protocol(80, false);
        (*pm)["https"] = make_protocol(443, true);
        prot_map = std::move(pm);

        // setup default headers
        default_headers = std::make_shared<header_map_t>(static_default_headers);
    }

    //! Adds a reference for a poll operation; called while the client or another operation holds one
    DLLLOCAL void ref() {
        ROreference();
    }

    //! Releases a reference
    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    //! Ends the use of this object by the client, which is being destroyed, and releases the client's reference
    /** The client's poll operations can still hold references */
    DLLLOCAL void clientDestroyed() {
        // cleanup() closed the socket; a close completes before the event that it posts, so memory that cannot be
        // allocated for the event (std::bad_alloc) leaves the socket closed, and a destructor cannot raise the error;
        // a socket that is still open, as the memory failed before its close started, is closed by its own
        // cleanup (qore_socket_private::closeForTeardown(); qore#8772)
        try {
            disconnect_unlocked();
        } catch (const std::bad_alloc&) {
        }
        // cleanup() ended the persistence of the client; any pin that is left ends with the client as well, and with it
        // the hold on the connection: a request or poll operation that still has the pin keeps the connection object
        // only, on which it can send nothing more, as its manager is closed (qore#9677); released outside the lock
        std::shared_ptr<HttpConnectionPin> old_pin;
        {
            AutoLocker al(msock->m);
            old_pin = takePinUnlocked();
        }
        // cleanup() closed the connection managers; any that is left ends with the client, not with its last poll
        // operation; released outside the locks
        std::shared_ptr<HttpClientConnectionManagerBase> mgr;
        HttpDerivedConnMgrs derived;
        std::vector<std::shared_ptr<HttpClientConnectionManagerBase>> retired;
        {
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            mgr = std::move(conn_mgr);
            conn_mgr.reset();
            derived = takeCrossOriginConnMgrLocked();
        }
        {
            std::lock_guard<std::mutex> lk(retired_lock);
            retired.swap(retired_mgrs);
            retired_count.store(0, std::memory_order_release);
        }
        // the socket is destroyed with the client
        msock = nullptr;
        deref();
    }

    DLLLOCAL ~qore_httpclient_priv() {
        assert(!msock);
        // cleanup() released the event queue configuration, and a request still in flight holds its own
        // reference to the sink, so this is the last reference and it holds nothing that can raise; the
        // sink is released with a sink of its own because a destructor has none to report to
        ExceptionSink xsink;
        event_sink->deref(&xsink);
        xsink.clear();
    }

    //! Returns the event sink of the client; the reference belongs to the client
    /** Requests pass it down the submit path so that the protocol layers can report their events to the
        event queue configured on this client
    */
    DLLLOCAL HttpClientEventSink* getEventSink() const {
        return event_sink;
    }

    //! Sets the event queue of the client and of its requests; the queue and argument references are taken
    /** The client's own socket reports the events of the operations it performs itself, and the sink reports
        the events of the requests that the connection manager performs on its pooled connections.

        Must be called with the client lock held.
    */
    DLLLOCAL void setEventQueueUnlocked(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
        // the sink needs references of its own; the socket consumes the caller's
        Queue* sink_q = q;
        if (sink_q) {
            sink_q->ref();
        }
        QoreValue sink_arg = arg.refSelf();
        qore_socket_ops(msock->socket).setEventQueue(xsink, q, arg, with_data);
        event_sink->set(xsink, sink_q, sink_arg, with_data);
    }

    //! Returns the configuration of the client; called with the socket's lock held
    /** @param receiver the object whose method returns the configuration, to create the trust store object in it for
        the calling code (qore#9565), or nullptr for a configuration that is not returned to Qore code
    */
    QoreHashNode* getConfig(my_socket_priv& priv, const QoreObject* receiver = nullptr) const {
        qore_socket_private& sock = *qore_socket_private::get(*priv.socket);
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode, nullptr);

        qore_hash_private* h = qore_hash_private::get(**rv);
        if (!additional_methods_map.empty()) {
            ReferenceHolder<QoreHashNode> amm(new QoreHashNode, nullptr);
            qore_hash_private* hh = qore_hash_private::get(**amm);
            for (auto& i : additional_methods_map) {
                hh->setKeyValueIntern(i.first.c_str(), i.second);
            }
            h->setKeyValueIntern("additional_methods", amm.release());
        }
        if (sock.assume_http_encoding != "ISO-8859-1") {
            h->setKeyValueIntern("assume_encoding", new QoreStringNode(sock.assume_http_encoding));
        }
        if (connect_timeout_ms != HTTPCLIENT_DEFAULT_CONNECT_TIMEOUT) {
            h->setKeyValueIntern("connect_timeout", connect_timeout_ms);
        }
        if (!default_path.empty()) {
            h->setKeyValueIntern("default_path", new QoreStringNode(default_path));
        }
        if (default_port != HTTPCLIENT_DEFAULT_PORT) {
            h->setKeyValueIntern("default_port", default_port);
        }
        if (!local_pct_encoding_set.empty()) {
            SimpleRefHolder<QoreStringNode> str(new QoreStringNode);
            for (auto& i : local_pct_encoding_set) {
                str->concat(i);
            }
            h->setKeyValueIntern("encode_chars", str.release());
        }
        if (enc) {
            h->setKeyValueIntern("encoding", new QoreStringNode(enc->getCode()));
        }
        if (encoding_passthru) {
            h->setKeyValueIntern("encoding_passthru", encoding_passthru);
        }
        if (error_passthru) {
            h->setKeyValueIntern("error_passthru", error_passthru);
        }
        if (default_headers && !default_headers->empty()) {
            ReferenceHolder<QoreHashNode> amm(new QoreHashNode, nullptr);
            qore_hash_private* hh = qore_hash_private::get(**amm);
            for (const auto& i : *default_headers) {
                header_map_t::const_iterator hi = static_default_headers.find(i.first);
                if (hi != static_default_headers.end() && hi->second == i.second) {
                    continue;
                }
                hh->setKeyValueIntern(i.first.c_str(), new QoreStringNode(i.second));
            }
            if (!amm->empty()) {
                h->setKeyValueIntern("headers", amm.release());
            }
        }
        // Output http_version based on http3_mode, http2_mode, and http11
        const char* version_str;
        if (http3_mode == HTTP3_MODE_REQUIRED) {
            version_str = "3.0";
        } else {
            switch (http2_mode) {
                case HTTP2_MODE_AUTO:
                    version_str = "auto";
                    break;
                case HTTP2_MODE_REQUIRED:
                    version_str = "2.0";
                    break;
                default:
                    version_str = http11 ? "1.1" : "1.0";
                    break;
            }
        }
        h->setKeyValueIntern("http_version", new QoreStringNode(version_str));
        // HTTP/3 mode
        {
            const char* h3_mode_str;
            switch (http3_mode) {
                case HTTP3_MODE_DISABLED:
                    h3_mode_str = "disabled";
                    break;
                case HTTP3_MODE_REQUIRED:
                    h3_mode_str = "required";
                    break;
                case HTTP3_MODE_AUTO:
                default:
                    h3_mode_str = "auto";
                    break;
            }
            h->setKeyValueIntern("http3_mode", new QoreStringNode(h3_mode_str));
        }
        if (max_redirects != HTTPCLIENT_DEFAULT_MAX_REDIRECTS) {
            h->setKeyValueIntern("max_redirects", max_redirects);
        }
        if (max_response_body_size) {
            h->setKeyValueIntern("max_response_body_size", max_response_body_size);
        }
        if (max_response_body_size_limit) {
            h->setKeyValueIntern("max_response_body_size_limit", max_response_body_size_limit);
        }
        {
            http_sensitive_header_set_t sh_set = copySensitiveHeaders();
            if (sh_set && !sh_set->empty()) {
                ReferenceHolder<QoreListNode> sh(new QoreListNode(stringTypeInfo), nullptr);
                for (const std::string& name : *sh_set) {
                    sh->push(new QoreStringNode(name), nullptr);
                }
                h->setKeyValueIntern("sensitive_headers", sh.release());
            }
        }
        if (!connection.password.empty()) {
            h->setKeyValueIntern("password", new QoreStringNode(connection.password));
        }
        if (pre_encoded_urls) {
            h->setKeyValueIntern("pre_encoded_urls", pre_encoded_urls);
        }
        if (prot_map && !prot_map->empty()) {
            ReferenceHolder<QoreHashNode> amm(new QoreHashNode, nullptr);
            qore_hash_private* hh = qore_hash_private::get(**amm);
            for (const auto& i : *prot_map) {
                // skip standard protocols always present
                if (i.second == -443 || i.second == 80) {
                    continue;
                }
                if (i.second < 0) {
                    ReferenceHolder<QoreHashNode> v(new QoreHashNode, nullptr);
                    qore_hash_private* vh = qore_hash_private::get(**v);
                    vh->setKeyValueIntern("ssl", true);
                    vh->setKeyValueIntern("port", -i.second);
                    hh->setKeyValueIntern(i.first.c_str(), v.release());
                } else {
                    hh->setKeyValueIntern(i.first.c_str(), i.second);
                }
            }
            if (!amm->empty()) {
                h->setKeyValueIntern("protocols", amm.release());
            }
        }
        if (proxy_connection.has_url()) {
            h->setKeyValueIntern("proxy", proxy_connection.get_url());
        }
        if (redirect_passthru) {
            h->setKeyValueIntern("redirect_passthru", redirect_passthru);
        }
        if (!http_fields_at_top_level.load(std::memory_order_relaxed)) {
            h->setKeyValueIntern("http_fields_at_top_level", false);
        }
        if (priv.cert && !priv.opaque_cert) {
            h->setKeyValueIntern("ssl_cert_data", priv.cert->getDER(nullptr));
        }
        if (priv.pk && !priv.opaque_key) {
            h->setKeyValueIntern("ssl_key_data", priv.pk->getDER(nullptr));
        }
        // an explicit setting, also False, is kept; without it, the client follows the process-wide TLS
        // verification mode (qore#8721)
        if (sock.ssl_verify_mode_set) {
            h->setKeyValueIntern("ssl_verify_cert", sock.ssl_verify_mode != SSL_VERIFY_NONE);
        }
        // the CA locations as set, also when they were read under a sandbox policy (qore#7518)
        if (!sock.getReportedCaFile().empty()) {
            h->setKeyValueIntern("ssl_ca_file", new QoreStringNode(sock.getReportedCaFile()));
        }
        if (!sock.getReportedCaPath().empty()) {
            h->setKeyValueIntern("ssl_ca_path", new QoreStringNode(sock.getReportedCaPath()));
        }
        // the pinned certificate in PEM format, which can be serialized and given to a client in another process
        // (qore#8723); the pin is never left out: if it cannot be encoded in PEM format, it is given in DER format,
        // which the option also takes, so that a client made from the configuration cannot accept another
        // certificate
        if (sock.hasSslPinnedCert()) {
            if (QoreStringNode* pem = q_ssl_get_cert_pem(sock.ssl_pinned_cert_der)) {
                h->setKeyValueIntern("ssl_pinned_cert", pem);
            } else {
                SimpleRefHolder<BinaryNode> der(new BinaryNode);
                der->append(sock.ssl_pinned_cert_der.data(), sock.ssl_pinned_cert_der.size());
                h->setKeyValueIntern("ssl_pinned_cert", der.release());
            }
        }
        // the trust store object, which cannot be serialized: a client that uses one is not serialized without it
        // (qoretechnologies/qore#7248)
        if (sock.ssl_trust_store) {
            QoreObject* ts = receiver
                ? qore_new_caller_object(receiver, QC_SSLTRUSTSTORE, getProgram(), sock.ssl_trust_store)
                : new QoreObject(QC_SSLTRUSTSTORE, getProgram(), sock.ssl_trust_store);
            // the object's reference: taken once the object exists
            sock.ssl_trust_store->ref();
            h->setKeyValueIntern("ssl_trust_store", ts);
        }
        if (timeout != HTTPCLIENT_DEFAULT_TIMEOUT) {
            h->setKeyValueIntern("timeout", timeout);
        }
        if (connection.has_url()) {
            h->setKeyValueIntern("url", connection.get_url(URL_NO_AUTH));
        }
        if (!connection.username.empty()) {
            h->setKeyValueIntern("username", new QoreStringNode(connection.username));
        }
        return rv.release();
    }

    DLLLOCAL void lock() { msock->m.lock(); }
    DLLLOCAL void unlock() { msock->m.unlock(); }

    //! Reports the send event of a request submitted by startPollSendRecvConnMgr()
    DLLLOCAL void reportPollSendEvent(const char* method, const char* msgpath, const QoreHashNode* headers,
            bool use_http11) {
        if (!event_sink->active()) {
            return;
        }
        QoreString req_line;
        std::string target_buf;
        req_line.sprintf("%s %s HTTP/%s", method, get_reported_request_target(method, msgpath, target_buf),
            use_http11 ? "1.1" : "1.0");
        event_sink->sendMessage(req_line, headers);
    }

    //! Creates a conn_mgr-backed poll operation for startPollSendRecv
    DLLLOCAL QoreObject* startPollSendRecvConnMgr(ExceptionSink* xsink, QoreObject* self,
            QoreHttpClientObject* client, const char* method, const char* path,
            const void* data, size_t size, const QoreHashNode* headers,
            const QoreEncoding* body_enc = nullptr, bool streaming_response = false,
            int pre_encoded_override = -1);

    //! Creates a conn_mgr-backed poll operation for startPollConnect
    DLLLOCAL QoreObject* startPollConnectConnMgr(ExceptionSink* xsink, QoreObject* self,
            QoreHttpClientObject* client);

    //! Returns a poll operation that reports the error of a failed connection acquire, with the given goal
    /** The I/O errors of a request are reported by its poll operation, never raised by the start* call: a new
        connection can fail (its connect is refused, or the server closes it) before the connection manager reserves
        it, and the acquire then raises the connection's error (qore#6111).
    */
    DLLLOCAL QoreObject* deferredAcquireErrorPollOp(ExceptionSink& acquire_xsink, const char* goal,
            uint64_t disconnect_gen, QoreObject* self, ExceptionSink* xsink);

    DLLLOCAL QoreObject* startPollSendRecv(ExceptionSink* xsink, QoreObject* self, QoreHttpClientObject* client,
            const QoreString* method, const QoreString* path, const AbstractQoreNode* data_save, const void* data,
            size_t size, const QoreHashNode* headers, const QoreEncoding* enc = nullptr,
            int pre_encoded_override = -1) {
        int global_mode = qore_global_http2_mode.load(std::memory_order_relaxed);
        bool lib_disabled = qore_check_option(QLO_DISABLE_HTTP2);
        bool h2_enabled = global_mode != HTTP2_MODE_DISABLED && !lib_disabled;
        // H2C_UPGRADE is deprecated by RFC 9113 §3.2 and never implemented;
        // raise the error here so the rejection is consistent across the
        // sync and async entry points regardless of routing.
        if (h2_enabled && http2_mode == HTTP2_MODE_H2C_UPGRADE) {
            xsink->raiseException("HTTP2-ERROR", "h2c-upgrade mode is not supported "
                "(deprecated by RFC 9113); use h2c (h2c-direct) mode for HTTP/2 cleartext "
                "with prior knowledge");
            return nullptr;
        }
        // Delegate to conn_mgr when enabled.  All protocol modes route
        // through conn_mgr now — AUTO+SSL picks HttpClientProtocol::
        // NEGOTIATE in getConnMgr, which drives per-connect ALPN via
        // NegotiatingHttpClientConnection and adopts the result into a
        // concrete H1/H2 connection.  The only legitimate bypass left
        // is the WebSocket upgrade path handled in send_internal.
        // All traffic routes through conn_mgr — no legacy fallback.
        return startPollSendRecvConnMgr(xsink, self, client,
            method->c_str(), path ? path->c_str() : nullptr,
            data, size, headers, enc, false, pre_encoded_override);
    }

    DLLLOCAL QoreObject* startPollSendAndStream(ExceptionSink* xsink, QoreObject* self,
            QoreHttpClientObject* client, const QoreString* method, const QoreString* path,
            const AbstractQoreNode* data_save, const void* data, size_t size,
            const QoreHashNode* headers, const QoreEncoding* enc = nullptr) {
        return startPollSendRecvConnMgr(xsink, self, client,
            method->c_str(), path ? path->c_str() : nullptr,
            data, size, headers, enc, true);
    }

    DLLLOCAL QoreObject* startPollConnect(ExceptionSink* xsink, QoreObject* self, QoreHttpClientObject* client) {
        return startPollConnectConnMgr(xsink, self, client);
    }

    DLLLOCAL void setNoDelay() {
        if (nodelay) {
            if (qore_socket_ops(msock->socket).setNoDelay(1)) {
                nodelay = false;
            }
        }
    }

    DLLLOCAL static void closeReferencedSocket(qore_socket_private* close_priv) {
        if (!close_priv) {
            return;
        }
        // the reference is released also when memory for the close cannot be allocated (std::bad_alloc, qore#8772)
        try {
            qore_socket_exec_close_private(close_priv);
        } catch (...) {
            close_priv->deref();
            throw;
        }
        close_priv->deref();
    }

    DLLLOCAL qore_socket_private* disconnect_unlocked_prepare_close() {
        qore_socket_private* close_priv = msock->socket->priv;
        if (close_priv->isOpen()) {
            close_priv->ref();
        } else {
            close_priv = nullptr;
        }
        proxy_connected = false;
        clearH2Session();
        clearH2ConnectStream();
        clearH3ConnectStream();
        clearStreamingChannel();
        return close_priv;
    }

    //! Makes the client not persistent, whatever its count; called with the client's lock held (qore#9677)
    /** @return the pin of the client, if any, which the caller releases after the lock
    */
    [[nodiscard]] DLLLOCAL std::shared_ptr<HttpConnectionPin> takePinUnlocked() {
        persistent_count = 0;
        std::shared_ptr<HttpConnectionPin> rv = std::move(pin);
        pin.reset();
        if (rv) {
            rv->release();
        }
        return rv;
    }

    //! Ends the use of the pinned connection of a client that stays persistent (qore#9677)
    /** For a change of the client's target or proxy: every request fails from then on until the client is not
        persistent any more, as the connection does not serve the new target; called with the client's lock held
    */
    DLLLOCAL void killPinUnlocked() {
        if (pin) {
            pin->kill();
        }
    }

    DLLLOCAL void disconnect_unlocked() {
        closeReferencedSocket(disconnect_unlocked_prepare_close());
    }

    //! Closes the client's connections; must not be called with the client's lock held
    /** @param end_persistence true for HTTPClient::disconnect(): the client is not persistent any more; false if the
        client itself, or code that uses it (HTTPClient::closeConnections()), has to give up a response that it
        does not read to its end: a persistent client then stays persistent, and its requests raise
        \c PERSISTENCE-ERROR, as the server must not be able to make it reconnect (qore#9677)
        @param expected if not nullptr, the channel of the streamed response that a read gives up: nothing is done if it
        is not held any more, as the response was given up already, and the client can hold the response of the next
        request (qore#9718)
    */
    DLLLOCAL void disconnectClient(bool end_persistence, const QoreChannel* expected = nullptr) {
        qore_socket_private* close_priv = nullptr;
        std::shared_ptr<HttpClientConnectionManagerBase> old_mgr;
        // the managers derived from the client's (qore#9201, qore#9281)
        HttpDerivedConnMgrs old_xo_mgr;
        // released after the lock (qore#9677)
        std::shared_ptr<HttpConnectionPin> old_pin;
        {
            AutoLocker al(msock->m);
            if (expected && streaming_recv_channel != expected) {
                return;
            }
            close_priv = disconnect_unlocked_prepare_close();
            if (end_persistence) {
                old_pin = takePinUnlocked();
            } else {
                killPinUnlocked();
            }
            // User-initiated disconnect: reset conn_mgr so pending poll ops fail
            // with SOCKET-NOT-OPEN and new connections are created on next request
            old_mgr = resetConnMgr(old_xo_mgr);
        }
        // the connections are closed after the lock is released; see resetConnMgr()
        closeDetachedConnMgr(old_mgr);
        closeDetachedXoConnMgr(old_xo_mgr);
        // the managers that the client retired are closed with it (qore#7741)
        closeRetiredConnMgrs();
        closeReferencedSocket(close_priv);
    }

    //! User-initiated conn_mgr reset; called with priv->m held
    /** Detaches the manager so a fresh one is created on the next request, and returns it; the caller drains its
        pool with closeDetachedConnMgr() after releasing priv->m, so pending poll ops get errors.  The pool is not
        drained here: closing a connection waits for the async I/O thread, which may be waiting for priv->m to close
        this client's own socket for another thread.

        Increases the number of user resets, with which a poll operation finds that its manager was closed here (see
        userDisconnectedSince()).

        @param old_xo_mgr output: the managers derived from it (see HttpDerivedConnMgrs), if any, which the caller
        retires and closes with closeDetachedXoConnMgr() after releasing priv->m (qore#9201)
    */
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> resetConnMgr(HttpDerivedConnMgrs& old_xo_mgr) {
#ifdef DEBUG
        // tests hold resetConnMgr() here, before detachConnMgr() takes conn_mgr_lock, to interleave it with a
        // concurrent getConnMgr() (qore#9663)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::ResetConnMgrBeforeDetach, nullptr);
#endif
        std::shared_ptr<HttpClientConnectionManagerBase> old_mgr = detachConnMgr(old_xo_mgr, true);
        // Clear the protocol-active flags — the next getConnMgr will
        // set them again for the new manager's protocol.
        http2_active = false;
        last_url_protocol = 0;
        http3_active = false;
        return old_mgr;
    }

    DLLLOCAL int adoptH1SocketIntoMsock(Http1ClientConnection* h1, bool detach_manager,
            ExceptionSink* xsink) {
        QoreObject* adopted_obj = nullptr;
        QoreSocketObject* adopted_priv = nullptr;
        if (detach_manager) {
            h1->setManager(nullptr);
        }
        if (h1->takeSocket(adopted_obj, adopted_priv, xsink)) {
            return -1;
        }

        if (!adopted_obj || !adopted_priv) {
            if (adopted_obj) {
                adopted_obj->deref(xsink);
            }
            xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
                "HTTP/1 connection completed but no socket was extracted");
            return -1;
        }

        my_socket_priv* adopted_msock = my_socket_priv::getPriv(*adopted_priv);
        qore_socket_private* close_priv = nullptr;
        // a persistent client stays persistent: the upgrade was started before the client was persistent, as an upgrade
        // of a persistent client is refused, and has a connection of its own, which the client's requests do not use
        // (qore#9677)
        {
            AutoLocker al(msock->m);
            AutoLocker bl(adopted_msock->m);

            close_priv = msock->socket->priv;
            if (close_priv->isOpen()) {
                close_priv->ref();
            } else {
                close_priv = nullptr;
            }

            QoreSocket* old_socket = msock->socket;
            msock->socket = adopted_msock->socket;
            adopted_msock->socket = old_socket;

            msock->socket->priv->outer_lock = &msock->m;
            adopted_msock->socket->priv->outer_lock = &adopted_msock->m;

            qore_socket_private* active = msock->socket->priv;
            qore_socket_private* old = adopted_msock->socket->priv;
            int64 old_bs = 0, old_br = 0, old_us = 0, old_ur = 0;
            old->takeTransferStats(old_bs, old_br, old_us, old_ur);
            // Clear pre-adoption pooled socket transfer stats so Layer 1 counters are neither
            // double-counted with event_sink nor leaked from other pooled requests, while
            // preserving any direct-socket stats previously accumulated on msock.
            active->clearStats();
            if (old_bs > 0 || old_us > 0) {
                active->tp_bytes_sent.fetch_add(old_bs, std::memory_order_relaxed);
                active->tp_us_sent.fetch_add(old_us, std::memory_order_relaxed);
            }
            if (old_br > 0 || old_ur > 0) {
                active->tp_bytes_recv.fetch_add(old_br, std::memory_order_relaxed);
                active->tp_us_recv.fetch_add(old_ur, std::memory_order_relaxed);
            }
            active->swapEventQueueState(*old);
            active->swapWarningQueueState(*old);
            // events reported for the client's requests identify the socket the client now owns
            event_sink->setId(active->getObjectIDForEvents());
            std::swap(active->assume_http_encoding, old->assume_http_encoding);
            std::swap(active->assume_http_encoding_resolved, old->assume_http_encoding_resolved);
            active->setEncoding(old->enc.load());

            proxy_connected = false;
            clearH2Session();
            clearH2ConnectStream();
            clearH3ConnectStream();
            clearStreamingChannel();
        }

        closeReferencedSocket(close_priv);
        adopted_obj->deref(xsink);
        return *xsink ? -1 : 0;
    }

    //! Connect via the conn_mgr for HTTPClient::connect()
    /** Returns 0 on success, -1 on error (with xsink set).  Called from
        QoreHttpClientObject::connect() so the legacy HTTPClient::connect()
        API still does what callers expect for HTTP traffic: fail fast on an
        unreachable server and leave a ready connection for subsequent sends.
        The ready connection stays in the manager pool because all HTTP send
        paths now route through the manager as well.

        Acquires a connection with the configured connect timeout,
        then releases its stream reservation.  The manager connects through the proxy of \a proxy, if any, so the
        correct scheme/host/port is used for proxied setups.

        @param snap one copy of the client's settings taken under the client's lock, so that a setURL() in another
        thread meanwhile cannot give the connection the host of one URL and the port or scheme of another (qore#9509);
        it has no pin, as an explicit connect ends the persistence of the client (qore#9677)
        @param xsink for exceptions
        @param client_locked true if the caller holds the client's lock (\c msock->m)
    */
    DLLLOCAL int connectViaConnMgr(const ClientUrlSnapshot& snap, ExceptionSink* xsink, bool client_locked) {
        assert(!snap.pin);
        const con_info& conn = snap.conn;
        if (!conn.has_url()) {
            xsink->raiseException("HTTPCLIENT-CONNECT-ERROR",
                "no URL set — cannot connect");
            return -1;
        }
        // Scheme follows the origin: it decides TLS-vs-plain for the
        // conn_mgr pool, and HTTPS-through-proxy is a CONNECT tunnel to
        // the origin that conn_mgr handles internally from the
        // proxy_info it was configured with in getConnMgr().
        const char* scheme = conn.ssl ? "https" : "http";
        int conn_to = snap.connect_timeout_ms > 0 ? snap.connect_timeout_ms : snap.timeout;
        int64 conn_deadline_us = conn_to > 0 ? q_get_monotonic_us() + (int64)conn_to * 1000 : 0;
        bool retried_same_gen = false;
        bool force_own_mgr = false;
        while (true) {
            uint64_t disconnect_gen = NoDisconnectGen;
            bool mgr_is_own = false;
            std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder = getConnMgr(snap, xsink, client_locked,
                &disconnect_gen, force_own_mgr, &mgr_is_own);
            if (*xsink || !mgr_holder) {
                return -1;
            }
            HttpClientConnectionManagerBase& mgr = *mgr_holder;
            HttpClientConnectionBase* hconn = qore_http_manager_ops(mgr).acquireConnectionRefForSink(scheme,
                conn.host.c_str(), conn.port, false, event_sink, xsink);
            if (!hconn || *xsink) {
                if (!client_locked && shouldRetryOnRetiredMgr(xsink, nullptr, mgr_holder, mgr_is_own,
                        disconnect_gen, conn_deadline_us, retried_same_gen, force_own_mgr)) {
                    continue;
                }
                return -1;
            }

            // Release the stream reservation and the reference taken by the
            // acquire.  The connection stays in the pool; the next send() finds it
            // ready and reserves a stream of its own.
            mgr.releaseConnection(hconn);
            ExceptionSink rel_xsink;
            hconn->deref(&rel_xsink);
            rel_xsink.clear();
            return 0;
        }
    }

    //! Returns the channel of the streamed response held, referenced, or nullptr if there is none
    /** A read of more than one part of a response takes it once: the next request of the client can replace the
        response in another thread meanwhile, and the reference keeps the address of the channel from being used for
        the channel of that request (qore#9718)

        @param content_type if not nullptr, receives the Content-Type that the body is decoded with

        Must be called without the client lock held.
    */
    DLLLOCAL QoreChannel* refStreamingChannel(std::string* content_type = nullptr) {
        AutoLocker al(msock->m);
        if (!streaming_recv_channel) {
            return nullptr;
        }
        if (content_type) {
            *content_type = streaming_content_type;
        }
        streaming_recv_channel->ref();
        return streaming_recv_channel;
    }

    //! Reads the next part of a streamed response from its channel; must be called without the client lock held
    /** @param expected the channel of the response that the caller reads, or nullptr for the one held; if another
        channel, or none, is held in its place, no part of another response is read (qore#9718), and an exception is
        raised if the response was given up (qore#9828)
        @param timeout_ms the limit of the wait for data; no limit if it is not positive
        @param xsink exception sink

        @return a hash with the data under \c "body"; without it, the response has ended; nullptr if an exception was
        raised, or if \a expected is nullptr and there is no channel
    */
    DLLLOCAL QoreHashNode* readStreamingChunk(QoreChannel* expected, int timeout_ms, ExceptionSink* xsink);

    //! Raises the error that a streamed response ended with; the caller has checked that \a h has one
    DLLLOCAL static void raiseStreamError(const QoreHashNode& h, ExceptionSink* xsink);

    //! Raises an exception for a read of a streamed response that is cut before its end (qore#9828)
    /** The error that the response ended with, if any, is raised, also if another read has reported it already;
        otherwise an exception is raised if the response was given up.  Must be called without the client lock held.

        @return true if an exception was raised, false if the response had neither
    */
    DLLLOCAL static bool raiseIfCut(QoreChannel* channel, ExceptionSink* xsink);

    //! Returns the end of the body read from the streaming receive channel and clears the channel
    /** @return an empty hash, or one with the trailer fields of the response under \c "trailers" (qore#6811)

        Must be called with the client lock held.
    */
    DLLLOCAL QoreHashNode* takeStreamingEnd(QoreChannel* expected) {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
        if (streaming_recv_channel == expected && streaming_trailers) {
            // the trailers are taken before they are stored: the store releases them if their member cannot be
            // created (std::bad_alloc), which must not leave them in streaming_trailers (qore#8772)
            QoreHashNode* trailers = streaming_trailers;
            streaming_trailers = nullptr;
            rv->setKeyValue("trailers", trailers, nullptr);
        }
        clearStreamingChannel(expected, true);
        return rv.release();
    }

    //! Keeps the channel of a streamed response for the reads of its body, in place of the one held
    /** @param channel the channel of the response
        @param content_type the Content-Type that the body is decoded with; taken over
        @param rest what the event with the response header held after it (qore#9718)

        Nothing that can raise an error is done after the old channel is released, so that a channel is never kept
        without the rest of its first event.

        Must be called with the client lock held.
    */
    DLLLOCAL void keepStreamingChannel(QoreChannel& channel, std::string& content_type,
            const ResponseEventRest& rest) {
        clearStreamingChannel();
        channel.ref();
        streaming_recv_channel = &channel;
        streaming_content_type.swap(content_type);
        streaming_pending_body = rest.refBody();
        streaming_trailers = rest.refTrailers();
    }

    //! Clears the streaming receive channel, closing it if open, with everything that belongs to its response
    /** @param expected if not nullptr, nothing is done if another channel, or none, is held
        @param ended true if the end of the response was read; otherwise the response is given up, and another thread
        that reads it gets an exception (qore#9828)

        Must be called with the client lock held.
    */
    DLLLOCAL void clearStreamingChannel(QoreChannel* expected = nullptr, bool ended = false) {
        if (expected && streaming_recv_channel != expected) {
            return;
        }
        if (streaming_recv_channel) {
            if (ended) {
                streaming_recv_channel->close();
            } else {
                streaming_recv_channel->giveUp();
#ifdef DEBUG
                // tests let a waiting reader see the closed channel here (qore#9828)
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamGivenUp);
#endif
            }
            ExceptionSink xsink;
            streaming_recv_channel->deref(&xsink);
            streaming_recv_channel = nullptr;
        }
        streaming_content_type.clear();
        if (streaming_trailers) {
            ExceptionSink xsink;
            streaming_trailers->deref(&xsink);
            streaming_trailers = nullptr;
        }
        if (streaming_pending_body) {
            streaming_pending_body->deref();
            streaming_pending_body = nullptr;
        }
        sse_recv_buffer.clear();
        sse_decoder.reset();
        sse_framer.reset();
    }

    //! Keeps the data of a read of the whole streamed body that timed out for the next read (qore#8991)
    /** Nothing is kept if the read failed otherwise, or if the stream is gone or was replaced by the one of the next
        request: the response was abandoned then.  The read has taken the data kept before, so its body starts with it.

        @param body the data; taken over if it is kept
        @param channel the channel that the read used
        @param xsink the exception of the read

        Must be called with the client lock held.
    */
    DLLLOCAL void keepTimedOutStreamedBody(SimpleRefHolder<BinaryNode>& body, const QoreChannel* channel,
            ExceptionSink& xsink) {
        if (streaming_recv_channel != channel || !body->size()
                || QoreStringDataHelper(xsink.getExceptionErr()) != "SOCKET-TIMEOUT") {
            return;
        }
        if (streaming_pending_body) {
            streaming_pending_body->deref();
        }
        streaming_pending_body = body.release();
    }

    //! Clears the conn_mgr-backed HTTP/2 extended CONNECT stream state.
    DLLLOCAL void clearH2ConnectStream(bool close_channel = true) {
        ExceptionSink xsink;
        if (h2_connect_channel) {
            if (close_channel) {
                h2_connect_channel->close();
            }
            h2_connect_channel->deref(&xsink);
            h2_connect_channel = nullptr;
        }
        if (h2_connect_conn) {
            h2_connect_conn->deref(&xsink);
            h2_connect_conn = nullptr;
        }
        xsink.clear();
        h2_connect_stream_id = 0;
        h2_connect_stream_closed = false;
        if (h2_connect_pending) {
            h2_connect_pending->deref();
            h2_connect_pending = nullptr;
        }
    }

    //! Clears the conn_mgr-backed HTTP/3 extended CONNECT stream state.
    DLLLOCAL void clearH3ConnectStream(bool close_channel = true) {
        ExceptionSink xsink;
        if (h3_connect_channel) {
            if (close_channel) {
                h3_connect_channel->close();
            }
            h3_connect_channel->deref(&xsink);
            h3_connect_channel = nullptr;
        }
        if (h3_connect_conn) {
            h3_connect_conn->deref(&xsink);
            h3_connect_conn = nullptr;
        }
        xsink.clear();
        h3_connect_stream_id = 0;
        h3_connect_stream_closed = false;
        if (h3_connect_pending) {
            h3_connect_pending->deref();
            h3_connect_pending = nullptr;
        }
    }

    DLLLOCAL int setNoDelay(bool nd) {
        AutoLocker al(msock->m);

        if (!msock->socket->isOpen()) {
            nodelay = true;
            return 0;
        }

        if (nodelay) {
            return 0;
        }

        if (qore_socket_ops(msock->socket).setNoDelay(1)) {
            return -1;
        }

        nodelay = true;
        return 0;
    }

    DLLLOCAL bool getNoDelay() const {
        AutoLocker al(msock->m);
        return nodelay;
    }

    //! Pins the client to its connection (qore#9677)
    /** No connection is made here: the client must be connected.  A client that is persistent already keeps its
        connection, and only the count is increased.
    */
    DLLLOCAL void setPersistent(ExceptionSink* xsink) {
        // released after the client's lock: another thread can replace the client's manager meanwhile and close the
        // connection, and the last reference to either closes connections, which waits for the I/O thread, which can
        // wait for the client's lock
        std::shared_ptr<HttpClientConnectionManagerBase> mgr;
        struct ConnectionHolder {
            HttpClientConnectionBase* conn = nullptr;

            ~ConnectionHolder() {
                if (conn) {
                    ExceptionSink rel_xsink;
                    conn->deref(&rel_xsink);
                    rel_xsink.clear();
                }
            }
        } holder;
        AutoLocker al(msock->m);

        if (pin) {
            assert(persistent_count);
            if (pin->isDead()) {
                qore_http_manager_ops::raisePinnedClosed(xsink);
                return;
            }
            ++persistent_count;
            return;
        }
        assert(!persistent_count);

        mgr = getConnMgrIfPresent();
        if (mgr) {
            holder.conn = qore_http_manager_ops(mgr.get()).pinConnection(connection.host.c_str(), connection.port,
                connection.ssl, xsink);
        }
        if (!holder.conn) {
            if (!*xsink) {
                xsink->raiseException("PERSISTENCE-ERROR", "HTTPClient::setPersistent() can only be called once an "
                    "initial connection has been established; currently there is no connection to the server");
            }
            return;
        }
        try {
            pin = std::make_shared<HttpConnectionPin>(holder.conn);
        } catch (...) {
            holder.conn->setIdleCloseHold(false);
            throw;
        }
        // the pin has the reference now
        holder.conn = nullptr;
        persistent_count = 1;
    }

    DLLLOCAL void clearPersistent() {
        // released after the lock
        std::shared_ptr<HttpConnectionPin> old_pin;
        AutoLocker al(msock->m);

        if (!persistent_count) {
            return;
        }
        assert(pin);
        if (!--persistent_count) {
            old_pin = takePinUnlocked();
        }
    }

    //! Raises \c PERSISTENCE-ERROR for a request of a persistent client that needs another connection (qore#9677)
    DLLLOCAL static void raisePinnedOther(ExceptionSink* xsink, const char* what) {
        xsink->raiseException("PERSISTENCE-ERROR", "%s needs a connection of its own, but the client is bound to its "
            "current connection with HTTPClient::setPersistent()", what);
    }

    //! Raises \c PERSISTENCE-ERROR instead of the error of a pinned connection that was closed before the submit
    /** For an error of the wait for the connection or of the submit: the request was not sent (qore#9677); the
        cancellation of the thread is still reported as such

        @return true if the error was replaced
    */
    DLLLOCAL static bool replacePinnedUnsentError(const HttpConnectionPin* p, ExceptionSink* xsink) {
        if (!p || !*xsink || !(p->isDead() || qore_http_manager_ops::isConnectionClosedError(*xsink)
                || qore_http_manager_ops::isOperationClosed(*p->get()))
                || qore_http_manager_ops::isCancelPending()) {
            return false;
        }
        xsink->clear();
        qore_http_manager_ops::raisePinnedClosed(xsink);
        return true;
    }

    //! Acquires the connection of a request: the pinned one, if any, or one from the pool (qore#9677)
    DLLLOCAL HttpClientConnectionBase* acquireRequestConnection(HttpClientConnectionManagerBase& mgr,
            const HttpConnectionPin* p, const con_info& c, bool streaming_send, ExceptionSink* xsink) {
        if (p && p->isDead()) {
            // also when the connection itself is still open: the client was changed to another target meanwhile
            qore_http_manager_ops::raisePinnedClosed(xsink);
            return nullptr;
        }
        return p
            ? qore_http_manager_ops(mgr).acquirePinned(p->get(), c.host.c_str(), c.port, c.ssl, streaming_send, xsink)
            : qore_http_manager_ops(mgr).acquireConnectionRefForSink(c.ssl ? "https" : "http", c.host.c_str(), c.port,
                streaming_send, event_sink, xsink);
    }

    //! As acquireRequestConnection() for a poll operation: a connection from the pool may still be connecting
    DLLLOCAL static HttpClientConnectionBase* acquireAsyncRequestConnection(HttpClientConnectionManagerBase& mgr,
            const HttpConnectionPin* p, const con_info& c, ExceptionSink* xsink) {
        if (p && p->isDead()) {
            // see acquireRequestConnection()
            qore_http_manager_ops::raisePinnedClosed(xsink);
            return nullptr;
        }
        return p
            ? qore_http_manager_ops(mgr).acquirePinned(p->get(), c.host.c_str(), c.port, c.ssl, false, xsink)
            : mgr.acquireConnectionAsyncRef(c.ssl ? "https" : "http", c.host.c_str(), c.port, xsink);
    }

    // issue #3474: process redirect messages correctly
    // sets the origin (scheme, host, and port) of a redirect target from an absolute URL with no path
    // NOTE: callers pass a copy of the request chain's connection, so redirects only affect the current request
    // chain, not the client's base URL
    DLLLOCAL int setRedirectOriginUnlocked(const char* str, con_info& connection, ExceptionSink* xsink,
            const prot_map_t* pm, int def_port) {
        assert(pm);
        // the protocol map and the default port are the request's snapshot of the client's settings (qore#9664),
        // and the origin, built from the authority of a redirect location that was resolved with RFC 3986, is
        // read strictly in every URL parse mode: the compatibility reading would take text in brackets that is
        // not an IPv6 address for the host, and a password in it would then be given in the errors of the
        // connection (qore#8827); the strict reading decides the host and the protocol, the snapshot the port
        // and TLS setting of that protocol
        QoreURL url(str, QURL_MODE_STRICT);
        if (!url.isValid() || !url.getHost()) {
            // the origin is not given: it is built from the authority of a reference without its user information,
            // so the text of a password that the parser does not read as one (ex: after a raw '#') can be in its
            // host, where q_mask_url_password() cannot find it; the caller appends the reference as
            // q_url_message_text() gives it: with its password masked, or "<masked>" if the URL parser refuses it
            // (qore#8912, qore#8959)
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "the origin of the URL cannot be parsed");
            return -1;
        }

        bool port_set = false;
        if (connection.set_url(url, port_set, xsink)) {
            return -1;
        }
        connection.set_host_masked(str);

        const prot_map_t& active_pm = *pm;
        const QoreString* tmp = url.getProtocol();
        if (tmp) {
            prot_map_t::const_iterator i = active_pm.find(tmp->c_str());
            if (i == active_pm.end()) {
                xsink->raiseException("HTTP-CLIENT-UNKNOWN-PROTOCOL", "protocol '%s' in redirect message is unknown",
                    tmp->c_str());
                return -1;
            }

            // set port only if it wasn't overridden in the URL
            if (!port_set && !connection.is_unix) {
                connection.port = get_port(i->second);
            }

            // set SSL setting from protocol default
            connection.ssl = get_ssl(i->second);
        } else {
            connection.ssl = false;
            if (!port_set && !connection.is_unix) {
                connection.port = def_port;
            }
        }
        return 0;
    }

    //! How a URI reference is named in an error message of resolveRequestTargetUnlocked()
    /** The text is built only when an error is raised, as the password of the reference is masked in it, which needs
        a parse of the reference that a reference that is resolved does not need (qore#8912)
    */
    struct HttpRefName {
        //! the reference as given, in UTF-8
        const char* ref_str;
        //! the length of the reference in bytes
        size_t ref_len;
        //! the connection of the request that received a redirect response, or nullptr for the URL of a request
        const con_info* request_conn;
        //! the target of the request that received a redirect response, if \a request_conn is set
        const std::string* request_target;
        //! the status code of the redirect response
        int code;

        //! Returns the name of the reference with any password masked, or \c "<masked>" for a reference that the URL
        //! parser refuses (qore#8959), and with the values of the query of the reference and of the request URL
        //! masked (qore#9001)
        DLLLOCAL std::string get() const {
            std::string rv = request_conn ? "redirect location '" : "request URL '";
            rv += mask_url_query_values(q_url_message_text(std::string(ref_str, ref_len)));
            rv += '\'';
            if (request_conn) {
                // the URL of the request for a message is made only for an error (qore#9640)
                rv += " from '";
                rv += get_request_url_msg(*request_conn, *request_target);
                rv += "' (code ";
                rv += std::to_string(code);
                rv += ')';
            }
            return rv;
        }
    };

    //! Resolves a URI reference against the URL of a request and returns the target it names
    /** RFC 3986 section 5.2 resolution, shared by redirects and by a request that selects its own target, so
        that both reach the same target for the same reference.  Everything works on octets: percent-encoded
        octets and an empty query are carried through as given, and only octets that cannot appear in a URI are
        encoded.  Any fragment is dropped, as a request target has none.

        A reference with no scheme and no authority keeps the connection of the base, so the base authority is
        never needed and is left empty.

        @param xsink exception sink
        @param err the error code raised for a reference that cannot be used
        @param what how to name the reference in an error message, e.g. \c "redirect location 'x' from 'y'
        (code 302)" or \c "request URL 'x'", built only for an error; the messages read \c "<what> has no host"
        @param ref_str the reference, in UTF-8
        @param ref_len the length of the reference in bytes
        @param base_conn the connection the reference is resolved against
        @param base_target the request target the reference is resolved against; percent-encoded
        @param conn output: the connection of the resolved target; keeps @p base_conn when the reference names
        no authority
        @param target output: the resolved request target; percent-encoded

        @return 0 if the reference was resolved, -1 if an exception was raised
    */
    DLLLOCAL int resolveRequestTargetUnlocked(ExceptionSink* xsink, const char* err, const HttpRefName& what,
            const char* ref_str, size_t ref_len, const con_info& base_conn, const std::string& base_target,
            con_info& conn, std::string& target, const prot_map_t* pm, int def_port) {
        // the base URI is the URI of the request the reference is resolved against (RFC 9110 section 10.2.2)
        QoreUriReference base;
        base.scheme = base_conn.ssl ? "https" : "http";
        base.has_scheme = true;
        base.has_authority = true;
        size_t qpos = base_target.find('?');
        if (qpos == std::string::npos) {
            base.path = base_target;
        } else {
            base.path = base_target.substr(0, qpos);
            base.query = base_target.substr(qpos + 1);
            base.has_query = true;
        }
        if (base.path.empty() || base.path[0] != '/') {
            base.path.insert(0, "/");
        }
        QoreUriReference ref;
        ref.parse(ref_str, ref_len, xsink);
        if (*xsink) {
            return -1;
        }
        QoreUriReference resolved = base.resolve(ref, xsink);
        if (*xsink) {
            return -1;
        }

        conn = base_conn;
        if (ref.has_scheme || ref.has_authority) {
            // user information in a reference is never used as credentials
            std::string authority = resolved.authority;
            std::string userinfo;
            bool has_userinfo = false;
            size_t at = authority.rfind('@');
            if (at != std::string::npos) {
                userinfo = authority.substr(0, at);
                has_userinfo = true;
                authority.erase(0, at + 1);
            }
            if (authority.empty()) {
                xsink->raiseException(err, "%s has no host", what.get().c_str());
                return -1;
            }
            // refuse characters in userinfo that terminate the authority in WHATWG URL parsers ('\\') or
            // are control characters, which cause a host parser differential with RFC 3986 (qore#9082)
            if (has_userinfo) {
                for (unsigned char c : userinfo) {
                    if (c == '\\' || c < 0x20 || c == 0x7f) {
                        xsink->raiseException(err, "%s has an invalid authority", what.get().c_str());
                        return -1;
                    }
                }
            }
            // the host is sent in the Host header and, through a proxy, in the request line
            if (!QoreUriReference::isValidAuthority(authority)) {
                xsink->raiseException(err, "%s has an invalid host", what.get().c_str());
                return -1;
            }
            std::string origin = resolved.scheme + "://" + authority + "/";
            if (setRedirectOriginUnlocked(origin.c_str(), conn, xsink, pm, def_port)) {
                xsink->appendLastDescription(": while processing %s", what.get().c_str());
                return -1;
            }
            for (unsigned char c : conn.host) {
                if (c <= 0x20 || c == 0x7f) {
                    xsink->raiseException(err, "%s has an invalid host", what.get().c_str());
                    return -1;
                }
            }
            // a request on a network connection must never be able to reach a local UNIX domain socket: a
            // redirect target is chosen by the server, and a request target can be built from a document
            // retrieved from one
            if (conn.is_unix && !base_conn.is_unix) {
                xsink->raiseException(err, "%s names a UNIX domain socket; only a request on a UNIX domain "
                    "socket can select one as its target", what.get().c_str());
                return -1;
            }
        }
        if (checkCredentialOrigin(conn, resolved.scheme.c_str(), xsink)) {
            return -1;
        }
        // only flags are kept for the messages of the request, not the text; a text is parsed only if it has an '@'
        // (qore#9640)
        std::string ref_text(ref_str, ref_len);
        if (ref.has_scheme || ref.has_authority) {
            conn.msg_origin_masked = con_info::ref_hides_more(ref_text);
            conn.msg_target_masked = false;
        } else if (!ref.path.empty() && ref.path[0] == '/') {
            // nothing of the earlier target is left
            conn.msg_target_masked = con_info::target_hides_more(ref_text);
        } else {
            // the earlier target can go on in the new one: a target that was masked stays masked
            std::string merged = ref.path.empty() ? base.path : base.path.substr(0, base.path.rfind('/') + 1);
            merged += ref_text;
            conn.msg_target_masked = conn.msg_target_masked || con_info::target_hides_more(base_target)
                || con_info::target_hides_more(merged);
        }
        // octets that cannot appear in a request target are percent-encoded; everything else is sent as received
        target.clear();
        QoreUriReference::appendEncoded(target, resolved.getRequestTarget(), xsink);
        return *xsink ? -1 : 0;
    }

    //! Resolves the URL of a request that selects its own target against the client's URL
    /** The client's URL and configuration are not changed; the result applies to one request only.

        @param xsink exception sink
        @param url the URL of the request: any RFC 3986 URI reference, resolved against the client's URL, so an
        absolute URL selects its own origin, a network-path reference changes the authority, and a relative
        reference, an empty reference, or a query-only reference addresses the client's own origin
        @param rv output: the resolved target

        @return 0 if the URL was resolved, -1 if an exception was raised
    */
    DLLLOCAL int resolveRequestUrlUnlocked(ExceptionSink* xsink, const QoreString& url, HttpRequestTarget& rv) {
        return resolveRequestUrlFrom(xsink, url, connection, default_path, rv, prot_map.get(), default_port);
    }

    //! Resolves the URL of a request that selects its own target against a copy of the client's URL
    /** The client's URL and configuration are copied under the client's lock into \a rv.client_snapshot, which the
        request then uses for its origin decisions and option values (qore#9281, qore#9664); must not be called with
        the client's lock held

        @return 0 if the URL was resolved, -1 if an exception was raised
    */
    DLLLOCAL int resolveRequestUrl(ExceptionSink* xsink, const QoreString& url, HttpRequestTarget& rv) {
        rv.client_snapshot = snapshotClientUrl();
        return resolveRequestUrlFrom(xsink, url, rv.client_snapshot.conn, rv.client_snapshot.default_path, rv,
            rv.client_snapshot.prot_map.get(), rv.client_snapshot.default_port);
    }

    //! Takes a consistent snapshot of the client's URL, proxy, maps, encoding, and scalar options while msock->m is held
    DLLLOCAL ClientUrlSnapshot snapshotClientUrlUnlocked() const {
        ClientUrlSnapshot snap;
        snap.conn = connection;
        snap.proxy = proxy_connection;
        snap.default_path = default_path;
        snap.settings_gen = settings_gen.load(std::memory_order_relaxed);
        snap.tls_settings_gen = msock->socket->priv->tls_settings_gen.load(std::memory_order_relaxed);
        snap.default_headers = default_headers;
        snap.prot_map = prot_map;
        snap.enc = enc;
        snap.effective_enc = enc ? enc : msock->socket->getEncoding();
        snap.assumed_encoding = getAssumedHttpEncoding();
        snap.ssl_verify_mode = msock->socket->priv->getSslVerifyModeSetting();
        snap.accept_all_certs = msock->socket->priv->ssl_accept_all_certs;
        snap.ssl_ca_file = msock->socket->priv->ssl_ca_file;
        snap.ssl_ca_path = msock->socket->priv->ssl_ca_path;
        if (QoreSSLTrustStore* ts = msock->socket->priv->getEffectiveTrustStore()) {
            ts->ref();
            snap.ssl_trust_store.reset(ts, [](QoreSSLTrustStore* p) { p->deref(); });
        }
        snap.ssl_pinned_cert_der = msock->socket->priv->ssl_pinned_cert_der;
        if (QoreSSLCertificate* cert = msock->opaque_cert
                ? const_cast<QoreSSLCertificate*>(*owned_cert)
                : msock->cert) {
            cert->ref();
            snap.client_cert.reset(cert, [](QoreSSLCertificate* p) { p->deref(); });
        }
        if (QoreSSLPrivateKey* key = msock->opaque_key
                ? const_cast<QoreSSLPrivateKey*>(*owned_key)
                : msock->pk) {
            key->ref();
            snap.client_key.reset(key, [](QoreSSLPrivateKey* p) { p->deref(); });
        }
        snap.timeout = timeout;
        snap.connect_timeout_ms = connect_timeout_ms;
        snap.max_redirects = max_redirects;
        snap.default_port = default_port;
        snap.max_response_body_size = max_response_body_size;
        snap.http11 = http11;
        snap.error_passthru = error_passthru;
        snap.redirect_passthru = redirect_passthru;
        snap.encoding_passthru = encoding_passthru;
        snap.pre_encoded_urls = pre_encoded_urls;
        snap.pin = pin;
        return snap;
    }

    //! One consistent copy of the client's URL, default path, maps, encoding, and scalar options, taken under msock->m
    /** A request takes it once and uses only the copy for everything that derives from the client's URL and options
        (qore#9291, qore#9664); must not be called with the client's lock held
    */
    DLLLOCAL ClientUrlSnapshot snapshotClientUrl() {
        AutoLocker al(msock->m);
        return snapshotClientUrlUnlocked();
    }

#ifdef DEBUG
    //! Debug-only: sets the URL armed with dbg_http_client_set_url_after_snapshot() on the client, as another thread
    //! calling setURL() would while a request is in progress (qore#9291); must be called after the request's copy of
    //! the client's URL was taken
    DLLLOCAL void debugSetUrlAfterSnapshot() {
        // a proxy URL armed for this point is set as setProxyURL() sets it (qore#9509)
        debugSetProxyUrlAt(QoreHttpClientDrainDebug::PROXY_POINT_AFTER_SNAPSHOT);
        std::string url = QoreHttpClientDrainDebug::get().takeSetUrlAfterSnapshot();
        if (url.empty()) {
            return;
        }
        ExceptionSink xsink;
        AutoLocker al(msock->m);
        setUrlUnlocked(url.c_str(), &xsink);
        xsink.clear();
    }

    //! Debug-only: sets the proxy URL armed with dbg_http_client_set_proxy_url_at() for \a point on the client
    /** The proxy URL and its credentials are written under the client's lock as another thread's setProxyURL() writes
        them, before it replaces the client's connection manager (qore#9509); must not be called with the client's
        lock or the lock of its connection manager held

        @param point a QoreHttpClientDrainDebug::ProxyPoint
    */
    DLLLOCAL void debugSetProxyUrlAt(int point) {
        std::string url = QoreHttpClientDrainDebug::get().takeSetProxyUrlAt(point);
        if (url.empty()) {
            return;
        }
        ExceptionSink xsink;
        if (point != QoreHttpClientDrainDebug::PROXY_POINT_AFTER_SNAPSHOT) {
            AutoLocker al(msock->m);
            setProxyUrlUnlocked(url.c_str(), &xsink);
            xsink.clear();
            return;
        }
        // as QoreHttpClientObject::setProxyURL() (or, for PROXY_CLEAR, the settings change and manager reset of
        // clearProxyURL(), which a client with a connection manager has no other socket to close for): the client's
        // manager is detached with the lock held and closed after it is released
        std::shared_ptr<HttpClientConnectionManagerBase> old_mgr;
        HttpDerivedConnMgrs old_xo_mgr;
        {
            AutoLocker al(msock->m);
            if (url == QoreHttpClientDrainDebug::PROXY_CLEAR) {
                settings_gen.fetch_add(1, std::memory_order_acq_rel);
                proxy_connection.clear();
            } else {
                setProxyUrlUnlocked(url.c_str(), &xsink);
            }
            old_mgr = resetConnMgr(old_xo_mgr);
        }
        xsink.clear();
        closeDetachedConnMgr(old_mgr);
        closeDetachedXoConnMgr(old_xo_mgr);
        closeRetiredConnMgrs();
    }
#endif

    //! Resolves the URL of a request that selects its own target against the given client URL and default path
    DLLLOCAL int resolveRequestUrlFrom(ExceptionSink* xsink, const QoreString& url, const con_info& base,
            const std::string& def_path, HttpRequestTarget& rv, const prot_map_t* pm, int def_port) {
        TempEncodingHelper str(url, QCS_UTF8, xsink);
        if (*xsink) {
            return -1;
        }
        // the base is the client's URL, whose path is the one a request without a path is sent to
        std::string base_path = base.path.empty()
            ? (def_path.empty() ? std::string("/") : def_path)
            : base.path;
        // the URL is given with any password masked in an error (qore#8912); the text ends at any NUL character, as
        // the message always did, while the reference is resolved with its whole size
        HttpRefName what{str->c_str(), strlen(str->c_str()), nullptr, nullptr, 0};
        return resolveRequestTargetUnlocked(xsink, "HTTP-CLIENT-URL-ERROR", what, str->c_str(),
            str->size(), base, base_path, rv.conn, rv.target, pm, def_port);
    }

    //! Processes a redirect response that is followed and determines the next request of the chain
    /** Resolves the \c Location value against the URL of the request that received the response according to
        RFC 3986 section 5.2, applies the method rules of RFC 9110 section 15.4, and records the redirect in the chain

        @param xsink exception sink
        @param chain the redirect chain
        @param code the status code of the redirect response
        @param status_message the status message of the redirect response, if any
        @param resp_headers the headers of the redirect response with lower-case names, if any
        @param location the \c Location value of the redirect response
        @param conn the connection of the request that received the redirect response
        @param target the request target of the request that received the redirect response
        @param method the method of the request that received the redirect response
        @param has_body true if the request that received the redirect response carries a body
        @param body_replayable false if the request body was streamed and cannot be sent again
        @param next output: the next request

        @return 0 if the redirect can be followed, -1 if an exception was raised
    */
    DLLLOCAL int prepareRedirect(ExceptionSink* xsink, HttpRedirectChain& chain, int code,
            const QoreStringNode* status_message, const QoreHashNode* resp_headers, const QoreStringNode& location,
            const con_info& conn, const std::string& target, const char* method, bool has_body,
            bool body_replayable, HttpRedirectTarget& next, const prot_map_t* pm, int def_port) {
        TempEncodingHelper loc(location, QCS_UTF8, xsink);
        if (*xsink) {
            return -1;
        }

        std::string request_url = get_request_url(conn, target);

        // the location is given with any password masked, as it is in every error of the redirect (qore#8912); the
        // request URL for a message, with a host that can hold credentials masked (qore#8827), is made only for an
        // error (qore#9640)
        HttpRefName what{loc->c_str(), loc->size(), &conn, &target, code};
        if (resolveRequestTargetUnlocked(xsink, "HTTP-CLIENT-REDIRECT-ERROR", what, loc->c_str(),
                loc->size(), conn, target, next.conn, next.target, pm, def_port)) {
            return -1;
        }
        std::string target_url = get_request_url(next.conn, next.target);

        // RFC 9110 sections 15.4.2 - 15.4.4: 303 is retrieved with GET, and a POST redirected with 301 or 302 is
        // changed to GET as all common user agents do; 307 and 308 repeat the request unchanged
        next.method = method;
        next.drop_body = !has_body;
        if (code == 303) {
            if (qore_ascii_strcasecmp(method, "HEAD")) {
                next.method = "GET";
            }
            next.drop_body = true;
        } else if ((code == 301 || code == 302) && !qore_ascii_strcasecmp(method, "POST")) {
            next.method = "GET";
            next.drop_body = true;
        }
        if (!next.drop_body && !body_replayable) {
            xsink->raiseException("HTTP-CLIENT-REDIRECT-ERROR", "cannot follow redirect code %d from '%s' to '%s': "
                "the %s request body was streamed and cannot be sent again", code,
                get_request_url_msg(conn, target).c_str(),
                get_request_url_msg(next.conn, next.target).c_str(), method);
            return -1;
        }
        // a request body that the caller sent to another origin than the client's is not sent to the client's
        // origin by a redirect from there, which would make that origin receive a request with the caller's body that
        // the caller did not send there (qore#9281)
        if (!next.drop_body && chain.isReturnToClientOrigin(next.conn)) {
            xsink->raiseException("HTTP-CLIENT-REDIRECT-ERROR", "cannot follow redirect code %d from '%s' to '%s': "
                "the %s request was sent to another origin than the client's, and its body is not sent to the "
                "client's origin", code, get_request_url_msg(conn, target).c_str(),
                get_request_url_msg(next.conn, next.target).c_str(), method);
            return -1;
        }

        ReferenceHolder<QoreHashNode> hop(new QoreHashNode(hashdeclHttpRedirectInfo, xsink), xsink);
        hop->setKeyValue("request_url", new QoreStringNode(request_url), xsink);
        hop->setKeyValue("status_code", code, xsink);
        if (status_message && !status_message->empty()) {
            hop->setKeyValue("status_message", status_message->stringRefSelf(), xsink);
        }
        hop->setKeyValue("location", location.stringRefSelf(), xsink);
        hop->setKeyValue("target_url", new QoreStringNode(target_url), xsink);
        hop->setKeyValue("headers", resp_headers
            ? resp_headers->hashRefSelf()
            : new QoreHashNode(autoTypeInfo), xsink);
        if (*xsink) {
            return -1;
        }
        if (!chain.hops) {
            chain.hops = new QoreListNode(hashdeclHttpRedirectInfo->getTypeInfo());
        }
        chain.hops->push(hop.release(), xsink);
        ++chain.count;
        return *xsink ? -1 : 0;
    }

    //! Raises a redirect event on the client's event queue, if any
    DLLLOCAL void doRedirectEvent(const QoreStringNode* location, const QoreStringNode* message) {
        msock->socket->priv->do_redirect_event(location, message, QORE_SOURCE_HTTPCLIENT);
    }

    //! Updates the request headers for the next request of a redirect chain
    DLLLOCAL void applyRedirectHeaders(const HttpRedirectChain& chain, const HttpRedirectTarget& next,
            QoreHashNode& request_headers, ExceptionSink* xsink) const {
        chain.applyOriginPolicy(next.conn, request_headers, xsink);
        if (next.drop_body) {
            remove_request_headers(request_headers, is_content_header, xsink);
        }
    }

    //! Sets the URL of the client; enc is the encoding of its text (qore#9200)
    DLLLOCAL int setUrlUnlocked(const char* str, ExceptionSink* xsink, const QoreEncoding* enc = QCS_DEFAULT) {
        ExceptionSink parse_sink;
        QoreURL url(&parse_sink, str, 0);

        if (!url.isValid()) {
            // a URL that is refused is not given in any form, also not with its password masked, as the credentials
            // in it cannot be found reliably; a URL whose text before "://" is not a scheme is not read as a URL
            // without a scheme, which would connect without TLS to the host after the "://" (qore#8959); the
            // parser's message, which gives no text of the URL, says why it is refused (qore#8827)
            q_raise_url_refused(xsink, "HTTP-CLIENT-URL-ERROR", "", parse_sink);
            return -1;
        }
        assert(!parse_sink);

        con_info next;
        bool port_set = false;
        if (next.set_url(url, port_set, xsink, enc)) {
            return -1;
        }
        next.set_host_masked(str);

        const QoreString* tmp = url.getProtocol();
        if (tmp) {
            prot_map_t::const_iterator i = prot_map->find(tmp->c_str());
            if (i == prot_map->end()) {
                // the protocol is looked up in the client's copy-on-write protocol map (qore#9664); the strict
                // reading refuses a URL whose text before "://" is not a scheme (qore#8959), but the compatibility
                // reading takes that text for the protocol, which can then hold the user information, so it is given
                // only if it is a scheme (qore#8912, qore#8827)
                if (QoreUriReference::isValidScheme(tmp->c_str(), tmp->size())) {
                    xsink->raiseException("HTTP-CLIENT-UNKNOWN-PROTOCOL", "protocol '%s' is not supported",
                        tmp->c_str());
                } else {
                    xsink->raiseException("HTTP-CLIENT-UNKNOWN-PROTOCOL", "the protocol of the URL is not a "
                        "valid scheme");
                }
                return -1;
            }

            // set port only if it wasn't overridden in the URL
            if (!port_set && !next.is_unix) {
                next.port = get_port(i->second);
            }

            // set SSL setting from protocol default
            next.ssl = get_ssl(i->second);
        } else {
            next.ssl = false;
            if (!port_set && !next.is_unix) {
                next.port = default_port;
            }
        }

        if (checkCredentialOrigin(next, tmp ? tmp->c_str() : nullptr, xsink)) {
            return -1;
        }
        // The original URL of connection-owned credentials is an HTTP(S) URL. Constructor protocol overrides
        // must not reinterpret its scheme or implicit port when establishing the binding.
        if (!owned_origin && (owned_cert || owned_key)) {
            bool https = tmp && !qore_ascii_strcasecmp(tmp->c_str(), "https");
            if (!tmp || (!https && qore_ascii_strcasecmp(tmp->c_str(), "http")) || https != next.ssl
                    || (!next.is_unix && !url.getPort() && next.port != (https ? 443 : 80))) {
                xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR",
                    "TLS client credentials require an unambiguous HTTP or HTTPS origin");
                return -1;
            }
            // the origin that the credentials are bound to is read strictly in every URL parse mode, as their other
            // origins are (qore_httpclient_set_owned_credentials()); a URL with user information after a raw '#'
            // ("https://a.example#:p@b.example") is refused by the parser in every mode, and a URL that the
            // strict reading refuses (one that only the compatibility reading accepts) or that the mode in effect
            // reads with another host or port is refused here; the URL is not given, as it can hold credentials
            // (qore#8827, qore#9640)
            QoreURL strict_url(str, QURL_MODE_STRICT);
            if (!strict_url.isValid() || !strict_url.getHost() || !url.getHost()
                    || *strict_url.getHost() != *url.getHost() || strict_url.getPort() != url.getPort()) {
                xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "ambiguous credential origin host: "
                    "the URL parse mode in effect reads another origin than the strict URL reading");
                return -1;
            }
        }
        // the URL for messages is made from the text of the URL once all of its parts are set (qore#9640)
        next.set_masked_text(str, url.getPassword());
        // the copies of the requests in progress are older than the client's settings from now on; a URL that is
        // refused changes nothing (qore#9509)
        settings_gen.fetch_add(1, std::memory_order_acq_rel);
        // the connection of a persistent client does not serve another origin (qore#9677)
        if (!is_same_origin(connection, next)) {
            killPinUnlocked();
        }
        connection = next;
        return 0;
    }

    //! Sets the proxy URL of the client; enc is the encoding of its text (qore#9200)
    DLLLOCAL int setProxyUrlUnlocked(const char* pstr, ExceptionSink* xsink,
            const QoreEncoding* enc = QCS_DEFAULT) {
        ExceptionSink parse_sink;
        QoreURL url(&parse_sink, pstr, 0);

        if (!url.isValid()) {
            // a proxy URL that is refused is not given in any form, as for setUrlUnlocked() (qore#8959); the parser's
            // message, which gives no text of the URL, says why it is refused (qore#8827)
            q_raise_url_refused(xsink, "HTTP-CLIENT-URL-ERROR", "proxy ", parse_sink);
            return -1;
        }
        assert(!parse_sink);

        // the proxy URL is set only if it is valid: a URL that is refused leaves the proxy URL as it was (qore#8710)
        con_info next;
        bool port_set = false;
        if (next.set_url(url, port_set, xsink, enc)) {
            return -1;
        }
        // a non-empty proxy value that names no host (ex: "/path", "http:///path", "abc/def", "?a=1", "   ") must
        // fail closed rather than leaving proxy_connection empty and connecting directly (qore#9707)
        if (!next.has_url() || std::all_of(next.host.begin(), next.host.end(),
                [](unsigned char c) { return qore_isspace(c); })) {
            xsink->raiseException("HTTP-CLIENT-URL-ERROR", "proxy URL has no host");
            return -1;
        }
        next.set_host_masked(pstr);

        const QoreString *tmp = url.getProtocol();
        if (tmp) {
            if (qore_ascii_strcasecmp(tmp->c_str(), "http") && qore_ascii_strcasecmp(tmp->c_str(), "https")) {
                // the protocol is given only if it is a scheme: the strict reading refuses a URL whose text before
                // "://" is not a scheme, but in the compatibility reading the protocol can hold the user information
                // (qore#8912, qore#8827, qore#8959)
                if (QoreUriReference::isValidScheme(tmp->c_str(), tmp->size())) {
                    xsink->raiseException("HTTP-CLIENT-PROXY-PROTOCOL-ERROR", "protocol '%s' is not supported for "
                        "proxies, only 'http' and 'https'", tmp->c_str());
                } else {
                    xsink->raiseException("HTTP-CLIENT-PROXY-PROTOCOL-ERROR", "the protocol of the proxy URL is not "
                        "a valid scheme; only 'http' and 'https' are supported for proxies");
                }
                return -1;
            }

            prot_map_t::const_iterator i = prot_map->find(tmp->c_str());
            assert(i != prot_map->end());

            // set port only if it wasn't overridden in the URL
            if (!port_set && !next.is_unix) {
                next.port = get_port(i->second);
            }

            // set SSL setting from protocol default
            next.ssl = get_ssl(i->second);
        } else {
            next.ssl = false;
            if (!port_set) {
                next.port = default_port;
            }
        }

        // the URL for messages is made from the text of the URL once all of its parts are set (qore#9640)
        next.set_masked_text(pstr, url.getPassword());
        // the copies of the requests in progress are older than the client's settings from now on; a URL that is
        // refused changes nothing (qore#9509)
        settings_gen.fetch_add(1, std::memory_order_acq_rel);
        proxy_connection = next;
        return 0;
    }

    DLLLOCAL void setUserPassword(const char* user, const char* pass) {
        assert(user && pass);
        AutoLocker al(msock->m);

        connection.setUserPassword(user, pass);
    }

    DLLLOCAL void clearUserPassword() {
        AutoLocker al(msock->m);
        connection.clearUserPassword();
    }

    DLLLOCAL void setProxyUserPassword(const char* user, const char* pass) {
        assert(user && pass);
        AutoLocker al(msock->m);

        settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
        proxy_connection.setUserPassword(user, pass);
    }

    DLLLOCAL void clearProxyUserPassword() {
        AutoLocker al(msock->m);
        settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
        proxy_connection.clearUserPassword();
    }

    DLLLOCAL void setHttpFieldsAtTopLevel(bool set) {
        http_fields_at_top_level.store(set, std::memory_order_relaxed);
    }

    DLLLOCAL bool getHttpFieldsAtTopLevel() const {
        return http_fields_at_top_level.load(std::memory_order_relaxed);
    }

    DLLLOCAL bool setErrorPassthru(bool set) {
        AutoLocker al(msock->m);
        bool rv = error_passthru;
        error_passthru = set;
        return rv;
    }

    DLLLOCAL bool getErrorPassthru() const {
        AutoLocker al(msock->m);
        return error_passthru;
    }

    DLLLOCAL bool setRedirectPassthru(bool set) {
        AutoLocker al(msock->m);
        bool rv = redirect_passthru;
        redirect_passthru = set;
        return rv;
    }

    DLLLOCAL bool getRedirectPassthru() const {
        AutoLocker al(msock->m);
        return redirect_passthru;
    }

    DLLLOCAL bool setEncodingPassthru(bool set) {
        AutoLocker al(msock->m);
        bool rv = encoding_passthru;
        encoding_passthru = set;
        return rv;
    }

    DLLLOCAL bool getEncodingPassthru() const {
        AutoLocker al(msock->m);
        return encoding_passthru;
    }

    DLLLOCAL void setEncoding(const QoreEncoding* qe) {
        SafeLocker sl(msock->m);
        msock->socket->setEncoding(qe);
        enc = qe;
    }

    DLLLOCAL const QoreEncoding* getEncoding() const {
        SafeLocker sl(msock->m);
        if (enc) {
            return enc;
        }
        return msock->socket->getEncoding();
    }

    DLLLOCAL void addHttpMethod(const char* method, bool enable) {
        additional_methods_map.insert(method_map_t::value_type(method, enable));
    }

    // issue #2340: duplicate headers are overwritten; duplicate headers are checked with a case-insensitive search
    // the last header that matches is used for sending
    DLLLOCAL static QoreStringNode* getHeaderString(strcase_set_t& hdrs, QoreHashNode& nh, const char* key,
            ExceptionSink* xsink) {
        SimpleRefHolder<QoreStringNode> str(new QoreStringNode);
        strcase_set_t::iterator i = hdrs.find(key);
        if (i == hdrs.end()) {
            hdrs.insert(i, key);
        } else {
            //printd(5, "qore_httpclient_priv::getHeaderString() taking '%s' -> setting '%s'\n", (*i).c_str(), key);
            // remove the key
            QoreValue t = nh.takeKeyValue((*i).c_str());
            assert(!t.isNothing());
            assert(t.getType() == NT_STRING || t.getType() == NT_LIST);
            t.discard(xsink);
            assert(!*xsink);
            // replace key in set with new case if different
            if (*i != key) {
                hdrs.erase(i);
                hdrs.insert(key);
            }
        }
        // the hash takes the reference, also when it cannot store it (std::bad_alloc), so the holder gives it up
        // first (qore#8772)
        QoreStringNode* rv = str.release();
        nh.setKeyValue(key, rv, xsink);
        assert(!*xsink);

        return rv;
    }

    // issue #2340: duplicate headers are overwritten; duplicate headers are checked with a case-insensitive search
    // the last header that matches is used for sending
    DLLLOCAL static QoreListNode* getHeaderList(strcase_set_t& hdrs, QoreHashNode& nh, const char* key,
            ExceptionSink* xsink) {
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
        strcase_set_t::iterator i = hdrs.find(key);
        if (i == hdrs.end()) {
            hdrs.insert(i, key);
        } else {
            //printd(5, "qore_httpclient_priv::getHeaderList() taking '%s' -> setting '%s'\n", (*i).c_str(), key);
            // remove the key
            ValueHolder t(nh.takeKeyValue((*i).c_str()), xsink);
            assert(!t->isNothing());
            assert(t->getType() == NT_STRING || t->getType() == NT_LIST);
            // replace key in set with new case if different
            if (*i != key) {
                hdrs.erase(i);
                hdrs.insert(key);
            }
        }
        // the hash takes the reference, also when it cannot store it (std::bad_alloc), so the holder gives it up
        // first (qore#8772)
        QoreListNode* rv = l.release();
        nh.setKeyValue(key, rv, xsink);
        assert(!*xsink);

        return rv;
    }

    DLLLOCAL static void addAppendHeader(strcase_set_t& hdrs, QoreHashNode& nh, const char* key, const QoreValue v,
            ExceptionSink* xsink) {
        if (v.getType() == NT_LIST) {
            QoreListNode* l = getHeaderList(hdrs, nh, key, xsink);
            ConstListIterator li(v.get<const QoreListNode>());
            while (li.next()) {
                QoreStringNodeValueHelper vh(li.getValue());
                l->push(vh.getReferencedValue(), xsink);
            }
            return;
        }

        QoreStringNodeValueHelper vh(v);
        if (!vh->empty()) {
            QoreStringNode* str = getHeaderString(hdrs, nh, key, xsink);
            if (!str->empty()) {
                str->concat(',');
            }
            str->concat(*vh, xsink);
            //printd(5, "qore_httpclient_priv::addAppendHeader() %s: %s\n", key, str->c_str());
        }
    }

    DLLLOCAL QoreStringNode* getHostHeaderValue() {
        AutoLocker al(msock->m);
        return getHostHeaderValueUnlocked(connection);
    }

    // always generate a Host header pointing to the host hosting the resource, not the proxy
    // (RFC 2616 is not totally clear on this, but other clients do it this way)
    DLLLOCAL QoreStringNode* getHostHeaderValueUnlocked(const con_info& connection) {
        //printd(5, "getHostHeaderValueUnlocked() connection %s:%d\n", connection.host.c_str(), connection.port);

        // RFC 7230 section 5.5: "if the connection's incoming TCP port number
        //   differs from the default port for the effective request URI's
        //   scheme, then a colon (":") and the incoming port number (in
        //   decimal form) are appended to the authority component"
        // https://tools.ietf.org/html/rfc7230#section-5.5
        // therefore, we don't include the port number if it's the default port for the protocol
        // an IPv6 address literal is given in brackets (RFC 9110 section 7.2, RFC 3986 section 3.2.2; qore#8645)
        if ((!connection.ssl && connection.port == 80) || (connection.ssl && connection.port == 443)) {
            return new QoreStringNode(qore_url_host(connection.host).c_str());
        }

        // issue #3474: Host: headers with UNIX domain sockets must be URL encoded
        if (connection.is_unix) {
            return new QoreStringNode(connection.unix_urlencoded_path.c_str());
        }
        return new QoreStringNode(qore_url_authority(connection.host, connection.port).c_str());
    }

    // called locked
    DLLLOCAL const char* getMsgPath(ExceptionSink* xsink, const con_info& connection, const char* mpath,
            QoreString& pstr, bool already_encoded, const std::string* snapshot_default_path,
            bool pre_encoded) {
        pstr.clear();

        // the default path of the request's copy of the client's URL (qore#9291)
        assert(snapshot_default_path);
        const std::string& def_path = *snapshot_default_path;

        // use default path if no path is set
        if (!mpath || !mpath[0]) {
            mpath = connection.path.empty()
                ? (def_path.empty() ? "/" : (const char*)def_path.c_str())
                : (const char*)connection.path.c_str();
        }

        if (already_encoded) {
            pstr.concat(mpath);
        } else if (pre_encoded) {
            if (check_pre_encoded_request_target(xsink, mpath)) {
                return nullptr;
            }
            pstr.concat(mpath);
        } else {
            // concat mpath to pstr, performing minimal URL encoding until '?'
            const char* p = mpath;
            size_t cancel_check = 0;
            while (*p) {
                if (++cancel_check % 100 == 0 && qore_check_cancel(xsink, "HTTP request path encoding")) {
                    return nullptr;
                }
                // Treat path data as bytes.  Plain char is signed on common
                // platforms, so using *p directly would classify every
                // non-ASCII UTF-8 byte as a control character and then pass
                // that negative value as QoreString::concat()'s size.
                const unsigned char c = static_cast<unsigned char>(*p);
                // Always encode control characters and non-ASCII UTF-8
                // bytes; an HTTP request target is an ASCII URI.
                if (c < 0x20 || c == 0x7f || c >= 0x80) {
                    pstr.sprintf("%%%02X", c);
                } else {
                    const char ch = static_cast<char>(c);
                    pct_encoding_map_t::const_iterator i = pct_encoding_map.find(ch);
                    if (i == pct_encoding_map.end()) {
                        pct_encoding_set_t::iterator j = local_pct_encoding_set.find(ch);
                        if (j == local_pct_encoding_set.end()) {
                            pstr.concat(ch);
                        } else {
                            QoreStringMaker tmp("%%%02X", c);
                            pstr.concat(tmp.c_str());
                        }
                    } else {
                        pstr.concat(i->second);
                    }
                }
                ++p;
            }
        }

        //printd(5, "qore_httpclient_priv::getMsgPath() cpath: '%s' dp: '%s' mpath: '%s' pstr: '%s'\n",
        //    !connection.path.empty() ? connection.path.c_str() : "",
        //    !default_path.empty() ? default_path.c_str() : "",
        //    mpath, pstr.c_str());
        return (const char*)pstr.c_str();
    }

    DLLLOCAL const char* checkMethod(ExceptionSink* xsink, const char* meth, bool& bodyp) const {
        // check if method is valid
        method_map_t::const_iterator i = method_map.find(meth);
        if (i == method_map.end()) {
            i = additional_methods_map.find(meth);
            if (i == additional_methods_map.end()) {
                xsink->raiseException("HTTP-CLIENT-METHOD-ERROR", "HTTP method (%s) not recognized.", meth);
                return nullptr;
            }
        }

        // make sure the capitalized version is used
        bodyp = i->second;
        return i->first.c_str();
    }

    //! Builds the headers of a request from the caller's headers and the client's configuration
    /** @param suppress_configured_origin_headers true if the request targets an origin other than the client's
        URL, in which case the headers that name or authenticate that origin — the \c Authorization built from
        the client's URL and any default \c Authorization, \c Cookie or \c Host header — are left out; headers
        supplied by the caller are for the target the caller named and are always kept
        @param via_proxy true if the request's copy of the client's proxy URL has a proxy (see ClientUrlSnapshot;
        qore#9509), in which case its \c Proxy-Connection headers are read as \c Connection headers are (several
        are joined into one)
    */
    DLLLOCAL QoreHashNode* getRequestHeaders(ExceptionSink* xsink, const QoreHashNode* headers,
            const QoreEncoding* string_body_enc, bool msg_body, bool send_chunked, bool& keep_alive,
            bool& host_override, bool suppress_configured_origin_headers,
            const std::set<std::string>* extra_origin_headers, const con_info* credential_conn, bool via_proxy,
            const header_map_t* default_hdrs, const QoreEncoding* effective_enc) {
        // the client's URL that the credentials come from: the copy that the request made its origin decisions with,
        // if given (qore#9281)
        assert(credential_conn);
        assert(default_hdrs);
        const con_info& cred_conn = *credential_conn;
        // a header value would be sent cut at a NUL character, or corrupt the message; a name is an ASCII HTTP token
        // (RFC 9110 section 5.6.2), as the HTTP/1.1 writer and HTTP/2 and HTTP/3 require (one such as "Host " or with
        // ':' would be read as another field), checked here so that the error is this class's; a pseudo-header field
        // name (":" first) is refused on every protocol, as the client sets the pseudo-header fields of a request
        // itself (qore#9195)
        if (q_check_http_header_values(headers, "HTTP-CLIENT-HEADER-ERROR", xsink, QHNR_TOKEN_NO_PSEUDO)) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> nh(new QoreHashNode(autoTypeInfo), xsink);
        bool transfer_encoding = false;
        // issue #1824: find content-type header, if any
        const char* ct = nullptr;
        if (headers) {
            // issue #2340 track headers in a case-insensitive way
            strcase_set_t hdrs;
            ConstHashIterator hi(headers);
            while (hi.next()) {
                // if one of the mandatory headers is found, then ignore it
                strcase_set_t::iterator si = header_ignore.find(hi.getKey());
                if (si != header_ignore.end()) {
                    continue;
                }

                // otherwise set the value in the hash
                const QoreValue n = hi.get();
                if (!n.isNothing()) {
                    if (!qore_ascii_strcasecmp(hi.getKey(), "transfer-encoding")) {
                        transfer_encoding = true;
                    } else if (!qore_ascii_strcasecmp(hi.getKey(), "host")) {
                        host_override = true;
                    }

                    addAppendHeader(hdrs, **nh, hi.getKey(), n, xsink);

                    if (!qore_ascii_strcasecmp(hi.getKey(), "connection")
                        || (via_proxy && !qore_ascii_strcasecmp(hi.getKey(), "proxy-connection"))) {
                        const char* conn = get_string_header(xsink, **nh, hi.getKey(), true);
                        if (*xsink) {
                            disconnect_unlocked();
                            return 0;
                        }
                        if (conn && !qore_ascii_strcasecmp(conn, "close")) {
                            keep_alive = false;
                        }
                    } else if (!qore_ascii_strcasecmp(hi.getKey(), "content-type")) {
                        const char* ct_value = get_string_header(xsink, **nh, hi.getKey(), true);
                        if (*xsink) {
                            disconnect_unlocked();
                            return nullptr;
                        }
                        if (ct_value && !qore_http_content_type_has_charset(ct_value)) {
                            ct = hi.getKey();
                        }
                    }
                }
            }
        }

        // add default headers if they weren't overridden
        for (const auto& hdri : *default_hdrs) {
            // a pseudo-header field is set by the client itself (qore#9195): the Qore methods refuse one as a default
            // header, and one set with the C++ API (setDefaultHeaderValue() or addDefaultHeaders()) is not sent
            if (hdri.first[0] == ':') {
                continue;
            }
            // a default header that names or authenticates the client's origin belongs to that origin only
            if (suppress_configured_origin_headers
                    && is_origin_bound_header(hdri.first.c_str(), extra_origin_headers)) {
                continue;
            }
            // look in original headers to see if the key was already given
            if (headers) {
                bool skip = false;
                ConstHashIterator hi(headers);
                while (hi.next()) {
                    if (!qore_ascii_strcasecmp(hi.getKey(), hdri.first.c_str())) {
                        skip = true;
                        break;
                    }
                }
                if (skip) {
                    continue;
                }
            }
            const char* hdr_value = hdri.second.c_str();
            // if there is no message body then do not send the "content-type" header
            if (!strcmp(hdri.first.c_str(), "Content-Type")) {
                if (!msg_body) {
                    continue;
                }
                if (!qore_http_content_type_has_charset(hdr_value)) {
                    ct = hdri.first.c_str();
                }
            }
            nh->setKeyValue(hdri.first.c_str(), new QoreStringNode(hdr_value), xsink);
        }

        // issue #1824: add ";charset=xxx" to Content-Type header if sending non-ISO-8891-1 text
        if (string_body_enc && ct) {
            // any string will be converted to the socket's encoding before sending, so we have to compare the socket's
            // encoding and not the string's; use the snapshot's effective encoding without writing back to this->enc
            // (qore#9664)
            const QoreEncoding* active_enc = effective_enc ? effective_enc : QCS_DEFAULT;
            if (active_enc != QCS_ISO_8859_1) {
                QoreValue ct_val = nh->getKeyValue(ct);
                assert(ct_val.getType() == NT_STRING);
                QoreStringValueHelper ct_str(ct_val);
                QoreStringNode* v = new QoreStringNode(*ct_str);
                QoreString code(string_body_enc->getCode());
                code.tolwr();
                v->sprintf(";charset=%s", code.c_str());
                nh->setKeyValue(ct, v, xsink);
            }
        }

        // set Transfer-Encoding: chunked if used with a send callback
        if (send_chunked && !transfer_encoding) {
            nh->setKeyValue("Transfer-Encoding", new QoreStringNode("chunked"), xsink);
        }

        // the credentials configured on the client belong to the origin of its URL and are sent only there
        if (!cred_conn.username.empty() && !suppress_configured_origin_headers) {
            if (!hasAuthorizationHeader(headers)) {
                QoreString tmp;
                tmp.sprintf("%s:%s", cred_conn.username.c_str(), cred_conn.password.c_str());
                QoreStringNode* auth_str = new QoreStringNode("Basic ");
                auth_str->concatBase64(&tmp);
                nh->setKeyValue("Authorization", auth_str, xsink);
            }
        }

        return nh.release();
    }

    //! process content type header
    DLLLOCAL int processContentType(ExceptionSink* xsink, QoreHashNode& ans) {
        const QoreStringNode* v = get_string_header_node(xsink, ans, "content-type");
        if (*xsink) {
            return -1;
        }

        if (!v) {
            return 0;
        }

        // see if there is a character set specification in the content-type header
        // save original content-type header before processing
        ans.setKeyValue("_qore_orig_content_type", v->refSelf(), xsink);

        const char* str = v->c_str();
        qore_http_media_type_param charset;
        if (qore_find_http_media_type_param(str, "charset", charset) && !charset.value.empty()) {
            printd(5, "qore_httpclient_priv::processContentType() setting encoding to '%s' from content-type "
                "header: '%s'\n", charset.value.c_str(), str);

            // set new encoding; the name is untrusted data, which selects only an encoding that Qore knows or a
            // standard character set, so that it never makes the registry of encodings grow without limit; any
            // other name leaves the socket's encoding unchanged, and the body is decoded by the rules for a
            // message without a usable charset (from _qore_orig_content_type; qore#6460)
            const QoreEncoding* enc = qore_find_untrusted_encoding(charset.value.data(), charset.value.size());
            if (enc) {
                msock->socket->setEncoding(enc);
            }
            // strip the charset parameter from the content-type
            SimpleRefHolder<QoreStringNode> nc(new QoreStringNode(str, charset.begin, v->getEncoding()));
            nc->trim_trailing();
            nc->concat(str + charset.end);
            // the header keeps the string, which str then points to
            str = nc->c_str();
            ans.setKeyValue("content-type", nc.release(), xsink);
        }
        // split into a list if ";" characters are present
        const char* p = strchr(str, ';');
        if (p) {
            bool multipart = false;
            ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
            do {
                // skip whitespace
                while (*str == ' ') str++;
                if (str != p) {
                    int len = p - str;
                    check_headers(str, len, multipart, ans, msock->socket->getEncoding(), xsink);
                    l->push(new QoreStringNode(str, len, msock->socket->getEncoding()), xsink);
                }
                str = p + 1;
            } while ((p = strchr(str, ';')));
            // skip whitespace
            while (*str == ' ') ++str;
            // add last field
            if (*str) {
                check_headers(str, strlen(str), multipart, ans, msock->socket->getEncoding(), xsink);
                l->push(new QoreStringNode(str, msock->socket->getEncoding()), xsink);
            }
            ans.setKeyValue("content-type", l.release(), xsink);
        }
        return 0;
    }

    DLLLOCAL const char* normalizeContentEncoding(ExceptionSink* xsink, QoreHashNode& ans, bool recv_callback,
            qore_uncompress_to_string_max_t& dec) {
        const char* content_encoding = get_string_header(xsink, ans, "content-encoding");
        if (*xsink) {
            return nullptr;
        }

        if (content_encoding) {
            const char* start = content_encoding;
            while (*start == ' ' || *start == '\t') {
                ++start;
            }
            const char* end = start;
            while (*end && *end != ',' && *end != ';' && *end != ' ') {
                ++end;
            }
            QoreString token;
            if (end > start) {
                token.concat(start, end - start);
            }

            // check for misuse of this header by including a character encoding value
            if (!token.empty() && (!qore_ascii_strncasecmp(token.c_str(), "iso", 3) || !qore_ascii_strncasecmp(token.c_str(), "utf-", 4))) {
                // an untrusted name, as for the Content-Type charset above (qore#6460)
                const QoreEncoding* enc = qore_find_untrusted_encoding(token.c_str(), token.size());
                if (enc) {
                    msock->socket->setEncoding(enc);
                }
                content_encoding = nullptr;
            } else if (!encoding_passthru && !token.empty()) {
                bool ignore_encoding = false;
                dec = get_decoder_for_content_encoding(token.c_str(), ignore_encoding);
                if (ignore_encoding) {
                    content_encoding = nullptr;
                } else if (!dec) {
                    // issue #2953 ignore unknown content encodings or a crash will result
                    content_encoding = nullptr;
                }
            }
        }

        return content_encoding;
    }

    //! Returns the encoding assumed for text response bodies whose encoding is not determined otherwise
    DLLLOCAL const QoreEncoding* getAssumedHttpEncoding() const {
        return QEM.findCreate(msock->socket->priv->getAssumedEncodingResolved());
    }

    //! Returns the Content-Type used to decode a response body
    /** A character encoding sent in the \c Content-Encoding header instead of in a \c charset parameter (see
        normalizeContentEncoding()) is added as the \c charset parameter if the \c Content-Type has none.

        @param ans the response headers
        @param ct the \c Content-Type value with any charset parameter, if any
    */
    DLLLOCAL std::string getBodyContentType(const QoreHashNode& ans, QoreValue ct) const {
        std::string rv;
        // the values can be inline short strings, which have no node (issue #7038)
        QoreStringDataHelper ct_str(ct);
        if (ct_str) {
            rv = ct_str.c_str();
        }
        QoreStringDataHelper ce(ans.getKeyValue("content-encoding"));
        if (!ce) {
            return rv;
        }
        const char* start = ce.c_str();
        while (*start == ' ' || *start == '\t') {
            ++start;
        }
        const char* end = start;
        while (*end && *end != ',' && *end != ';' && *end != ' ') {
            ++end;
        }
        std::string token(start, end - start);
        if (token.empty() || (qore_ascii_strncasecmp(token.c_str(), "iso", 3) && qore_ascii_strncasecmp(token.c_str(), "utf-", 4))) {
            return rv;
        }
        qore_http_media_type_param charset;
        if (!rv.empty() && qore_find_http_media_type_param(rv.c_str(), "charset", charset)) {
            return rv;
        }
        // a message with no type but a character encoding is text
        if (rv.empty()) {
            rv = "text/plain";
        }
        rv += "; charset=";
        rv += token;
        return rv;
    }

    /** @param request_target the target of a request that selects its own URL, or nullptr for a request sent to
        the client's URL with @p mpath as its request target
    */
    DLLLOCAL QoreHashNode* send_internal(ExceptionSink* xsink, const char* mname, const char* meth, const char* mpath,
        const QoreHashNode* headers, const QoreStringNode* body, const void* data, unsigned size,
        const ResolvedCallReferenceNode* send_callback, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback = nullptr, QoreObject* obj = nullptr,
        OutputStream* os = nullptr, InputStream* is = nullptr, size_t max_chunk_size = 0,
        const ResolvedCallReferenceNode* trailer_callback = nullptr, bool streaming = false,
        const HttpRequestTarget* request_target = nullptr, int pre_encoded_override = -1);

    //! Conn_mgr dispatch path for synchronous request/response and streaming operations
    DLLLOCAL QoreHashNode* send_internal_conn_mgr(ExceptionSink* xsink, const char* mname, const char* meth,
        const char* mpath, const QoreHashNode* headers, const QoreStringNode* msg_body, const void* data,
        unsigned size, const ResolvedCallReferenceNode* send_callback, bool getbody, QoreHashNode* info,
        int timeout_ms, const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream* os,
        InputStream* is, size_t max_chunk_size, const ResolvedCallReferenceNode* trailer_callback,
        bool streaming = false, const HttpRequestTarget* request_target = nullptr, int pre_encoded_override = -1);

    //! Conn_mgr dispatch path for HTTP/1 WebSocket Upgrade handshakes
    DLLLOCAL QoreHashNode* send_websocket_upgrade_conn_mgr(ExceptionSink* xsink, const char* mname,
        const char* meth, const char* mpath, const QoreHashNode* headers, const QoreStringNode* msg_body,
        const void* data, unsigned size, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback = nullptr, QoreObject* obj = nullptr,
        const HttpRequestTarget* request_target = nullptr, int pre_encoded_override = -1);

    // Parse Alt-Svc header value and update the cache
    DLLLOCAL void parseAltSvc(const char* value, const char* host, int port);

    // Look up Alt-Svc entry for a given origin; returns nullptr if not found or expired
    DLLLOCAL std::optional<AltSvcEntry> lookupAltSvc(const char* host, int port);

    //! Remove Alt-Svc entry (used on QUIC disconnect for clean slate)
    DLLLOCAL void removeAltSvc(const char* host, int port) {
        std::string origin = std::string(host) + ":" + std::to_string(port);
        std::lock_guard<std::mutex> al(alt_svc_lock);
        alt_svc_cache.erase(origin);
    }

    //! Mark Alt-Svc entry as failed with a backoff period
    /** Prevents repeated QUIC upgrade attempts to a broken endpoint.
        The entry remains in the cache but lookupAltSvc() will skip it
        until the backoff expires.  New Alt-Svc headers from the server
        do not reset the backoff — only expiry does.
    */
    DLLLOCAL void markAltSvcFailed(const char* host, int port) {
        std::string origin = std::string(host) + ":" + std::to_string(port);
        std::lock_guard<std::mutex> al(alt_svc_lock);
        auto it = alt_svc_cache.find(origin);
        if (it != alt_svc_cache.end()) {
            // 5-minute backoff before retrying QUIC for this origin
            it->second.retry_after = altSvcNow() + 300;
        } else {
            // Insert a backoff-only placeholder with port=0 so parseAltSvc()
            // preserves the backoff (it keeps retry_after when updating
            // existing entries) even if the next response re-advertises Alt-Svc.
            int64 now = altSvcNow();
            alt_svc_cache[origin] = AltSvcEntry{0, now + 3600, now + 300};
        }
    }

    //! Parsed auth challenge from WWW-Authenticate / Proxy-Authenticate header
    struct AuthChallenge {
        std::string scheme;  //!< the scheme in lower case, such as "basic" or "digest"
        std::map<std::string, std::string> params;  //!< realm, nonce, qop, algorithm, etc. (an ordered map, qore#7750)
    };

    //! Adds the challenges of a WWW-Authenticate or Proxy-Authenticate field value to a list
    /** A field value can have several challenges, separated by commas as their parameters are (RFC 9110 section
        11.6.1): a name that "=" does not follow is the scheme of the next challenge.  The token of a scheme such as
        Negotiate is read as a parameter or a scheme that is not known, and has no effect.
        @param p the raw field value
        @param challenges the challenges in the order of the server
    */
    static void parseAuthChallenges(const char* p, std::vector<AuthChallenge>& challenges) {
        auto is_space = [](char c) { return c == ' ' || c == '\t'; };
        while (true) {
            while (is_space(*p) || *p == ',') {
                ++p;
            }
            if (!*p) {
                return;
            }

            const char* name_start = p;
            while (*p && *p != '=' && *p != ',' && !is_space(*p)) {
                ++p;
            }
            std::string name(name_start, p - name_start);
            for (auto& c : name) {
                c = qore_ascii_tolower(c);
            }
            // spaces around "=" are accepted (RFC 9110 section 5.6.3)
            while (is_space(*p)) {
                ++p;
            }
            if (*p != '=') {
                challenges.push_back(AuthChallenge{std::move(name), {}});
                continue;
            }
            ++p;
            while (is_space(*p)) {
                ++p;
            }

            std::string value;
            if (*p == '"') {
                ++p;
                while (*p && *p != '"') {
                    if (*p == '\\' && *(p + 1)) {
                        ++p;
                    }
                    value += *p++;
                }
                if (*p == '"') {
                    ++p;
                }
            } else {
                const char* value_start = p;
                while (*p && *p != ',' && !is_space(*p)) {
                    ++p;
                }
                value.assign(value_start, p - value_start);
            }
            if (!challenges.empty()) {
                challenges.back().params[name] = std::move(value);
            }
        }
    }

    //! Returns the challenges of a response in the order of the server; the field can be given more than once
    static std::vector<AuthChallenge> getAuthChallenges(const QoreHashNode& ans, const char* header) {
        std::vector<AuthChallenge> rv;
        auto add = [&rv](const QoreValue& v) {
            if (v.getType() == NT_STRING) {
                QoreStringNodeValueHelper str(v);
                parseAuthChallenges(str->c_str(), rv);
            }
        };
        QoreValue v = ans.getKeyValue(header);
        if (v.getType() == NT_LIST) {
            ConstListIterator i(v.get<const QoreListNode>());
            while (i.next()) {
                add(i.getValue());
            }
        } else {
            add(v);
        }
        return rv;
    }

    //! Compute a hex MD5 or SHA-256 digest of the input string
    /** @param input the string to hash
        @param use_sha256 if true, use SHA-256; otherwise MD5
        @return hex-encoded digest string, or empty on error
    */
    static std::string hexDigest(const std::string& input, bool use_sha256 = false) {
        DigestHelper dh(input.c_str(), input.size());
        const EVP_MD* md = use_sha256 ? EVP_sha256() : EVP_md5();
        if (dh.doDigest("DIGEST-ERROR", md)) {
            return {};
        }
        QoreString hex;
        dh.getString(hex);
        return hex.c_str();
    }

    //! Escapes a string for a quoted-string of an authorization parameter (RFC 9110 section 5.6.4)
    static std::string quoteString(const std::string& str) {
        std::string rv;
        rv.reserve(str.size());
        for (char c : str) {
            if (c == '"' || c == '\\') {
                rv += '\\';
            }
            rv += c;
        }
        return rv;
    }

    //! Returns true if a list of qop values, separated by commas, has the value "auth"
    static bool hasAuthQop(const std::string& qop) {
        const char* const separators = ", \t";
        size_t start = 0;
        while ((start = qop.find_first_not_of(separators, start)) != std::string::npos) {
            size_t end = qop.find_first_of(separators, start);
            if (end == std::string::npos) {
                end = qop.size();
            }
            if (!qore_ascii_strcasecmp(qop.substr(start, end - start).c_str(), "auth")) {
                return true;
            }
            start = end;
        }
        return false;
    }

    //! Compute Digest auth response per RFC 7616
    /** @param method HTTP method
        @param uri request URI
        @param username
        @param password
        @param ac parsed auth challenge parameters
        @return the complete "Digest ..." header value, or nullptr on error, or if the challenge asks for an algorithm
        or a protection that is not supported
    */
    static QoreStringNode* computeDigestAuth(const char* method, const char* uri,
            const char* username, const char* password,
            const AuthChallenge& ac) {
        auto realm_it = ac.params.find("realm");
        auto nonce_it = ac.params.find("nonce");
        if (realm_it == ac.params.end() || nonce_it == ac.params.end()) {
            return nullptr;
        }
        const std::string& realm = realm_it->second;
        const std::string& nonce = nonce_it->second;

        // Check algorithm — default MD5
        bool use_sha256 = false;
        auto algo_it = ac.params.find("algorithm");
        if (algo_it != ac.params.end() && !algo_it->second.empty()) {
            if (qore_ascii_strcasecmp(algo_it->second.c_str(), "SHA-256") == 0) {
                use_sha256 = true;
            } else if (qore_ascii_strcasecmp(algo_it->second.c_str(), "MD5") != 0) {
                // a challenge with another algorithm is ignored (RFC 7616 section 3.3)
                return nullptr;
            }
        }

        // Check qop
        auto qop_it = ac.params.find("qop");
        bool has_qop = (qop_it != ac.params.end() && !qop_it->second.empty());
        if (has_qop && !hasAuthQop(qop_it->second)) {
            // only the protection "auth" is supported: a challenge without it is ignored too
            return nullptr;
        }

        // Generate cnonce (16 random bytes → hex)
        unsigned char cnonce_bytes[16];
        {
            QoreOpenSSLErrorScope err_scope;
            RAND_bytes(cnonce_bytes, sizeof(cnonce_bytes));
        }
        char cnonce_hex[33];
        for (int i = 0; i < 16; ++i) {
            snprintf(cnonce_hex + i * 2, 3, "%02x", cnonce_bytes[i]);
        }
        std::string cnonce(cnonce_hex, 32);

        // nonce count (always "00000001" — we only retry once)
        const char* nc = "00000001";

        // HA1 = H(username:realm:password)
        std::string a1 = std::string(username) + ":" + realm + ":" + password;
        std::string ha1 = hexDigest(a1, use_sha256);
        if (ha1.empty()) {
            return nullptr;
        }

        // HA2 = H(method:uri)
        std::string a2 = std::string(method) + ":" + uri;
        std::string ha2 = hexDigest(a2, use_sha256);
        if (ha2.empty()) {
            return nullptr;
        }

        // response = H(HA1:nonce:nc:cnonce:qop:HA2) if qop
        //          = H(HA1:nonce:HA2) if no qop
        std::string resp_input;
        if (has_qop) {
            resp_input = ha1 + ":" + nonce + ":" + nc + ":" + cnonce + ":auth:" + ha2;
        } else {
            resp_input = ha1 + ":" + nonce + ":" + ha2;
        }
        std::string response = hexDigest(resp_input, use_sha256);
        if (response.empty()) {
            return nullptr;
        }

        // Build the header value
        QoreStringNode* hdr = new QoreStringNode;
        hdr->sprintf("Digest username=\"%s\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", response=\"%s\"",
            quoteString(username).c_str(), quoteString(realm).c_str(), quoteString(nonce).c_str(),
            quoteString(uri).c_str(), response.c_str());
        if (has_qop) {
            hdr->sprintf(", qop=auth, nc=%s, cnonce=\"%s\"", nc, cnonce.c_str());
        }
        if (use_sha256) {
            hdr->concat(", algorithm=SHA-256");
        }
        auto opaque_it = ac.params.find("opaque");
        if (opaque_it != ac.params.end()) {
            hdr->sprintf(", opaque=\"%s\"", quoteString(opaque_it->second).c_str());
        }
        return hdr;
    }

    //! Returns true if the headers given for a request have an \c Authorization header, whatever its value
    DLLLOCAL static bool hasAuthorizationHeader(const QoreHashNode* headers) {
        if (headers) {
            ConstHashIterator hi(headers);
            while (hi.next()) {
                if (!qore_ascii_strcasecmp(hi.getKey(), "Authorization")) {
                    return true;
                }
            }
        }
        return false;
    }

    //! Attempt to compute an auth response for a 401/407 challenge
    /** @param code HTTP status code (401 or 407)
        @param ans response hash with headers
        @param meth HTTP method
        @param mpath request path
        @param req_conn the connection that the request was sent to: the client's own, or the one of a request that
        names its own target or of a followed redirect
        @param client_conn the client's URL that the request made its origin decisions with, whose credentials answer
        a 401 challenge (qore#9281)
        @param proxy_conn the request's copy of the client's proxy URL, which its connection manager connects
        through: its credentials answer a 407 challenge of the proxy to a plain request, never the client's current
        ones, which another thread can change meanwhile (qore#9509)
        @param headers the headers that the caller gave for the request: a 401 challenge to a request whose
        \c Authorization header the caller gave, also without a value, is not answered with the client's credentials
        @param nh request headers (will be modified to add auth header)
        @param xsink exception sink
        @return true if an auth header was computed and the request should be retried, or if an exception was raised;
        no exception is raised if the return value is false
    */
    bool tryAuthChallenge(int code, QoreHashNode& ans, const char* meth,
            const char* mpath, const con_info& req_conn, const con_info& client_conn, const con_info& proxy_conn,
            const QoreHashNode* headers, QoreHashNode* nh, ExceptionSink* xsink) {
#ifdef DEBUG
        if (code == 407) {
            debugSetProxyUrlAt(QoreHttpClientDrainDebug::PROXY_POINT_AUTH_CHALLENGE);
        }
#endif
        const char* challenge_hdr = (code == 401) ? "www-authenticate" : "proxy-authenticate";
        const char* auth_hdr = (code == 401) ? "Authorization" : "Proxy-Authorization";
        const con_info& creds = (code == 401) ? client_conn : proxy_conn;

        if (creds.username.empty() || (code == 401 && hasAuthorizationHeader(headers))) {
            return false;
        }

        // only a proxy that gets the request itself is answered, as for each request without TLS: a 407 of the server
        // in a CONNECT tunnel is no challenge of the proxy, and the answer would be left out of the repeated request
        if (code == 407 && (!proxy_conn.has_url() || req_conn.ssl)) {
            return false;
        }

        // the first Digest challenge that can be answered is used (RFC 7616 section 3.7), and Basic only without one
        const std::vector<AuthChallenge> challenges = getAuthChallenges(ans, challenge_hdr);
        QoreStringNode* auth_value = nullptr;
        bool basic = false;
        for (const AuthChallenge& ac : challenges) {
            if (ac.scheme == "basic") {
                basic = true;
            }
            if (ac.scheme != "digest") {
                continue;
            }
            // the "uri" of the response is the request target as it is sent (RFC 7616 section 3.4.6; qore#9089):
            // the absolute-form for a proxy challenge to a request sent through a plain HTTP proxy
            std::string target_buf;
            const char* digest_uri;
            if (code == 407) {
                target_buf = get_plain_proxy_request_target(req_conn, meth, mpath);
                digest_uri = target_buf.c_str();
            } else {
                digest_uri = get_reported_request_target(meth, mpath, target_buf);
            }
            auth_value = computeDigestAuth(meth, digest_uri, creds.username.c_str(), creds.password.c_str(), ac);
            if (auth_value) {
                break;
            }
        }
        if (!auth_value && basic) {
            QoreString tmp;
            tmp.sprintf("%s:%s", creds.username.c_str(), creds.password.c_str());
            auth_value = new QoreStringNode("Basic ");
            auth_value->concatBase64(&tmp);
        }

        if (!auth_value) {
            return false;
        }
        SimpleRefHolder<QoreStringNode> auth_holder(auth_value);

        // the header is built after the headers of the request were checked, from the credentials and from the
        // challenge of the peer: it is checked as every other header value (qore#9093); the value is not shown, as
        // it carries credentials; the caller ends the request when an exception was raised
        if (q_check_http_string(*auth_holder, auth_hdr, "authorization headers", "HTTP-CLIENT-HEADER-ERROR", true,
                xsink)) {
            return true;
        }

        // credentials that were already sent and rejected are not sent again: the request would be rejected again,
        // and the peer may have closed the connection after rejecting it
        {
            std::string sent;
            // the value can be an inline short string, which has no node (issue #7038)
            QoreStringDataHelper v(nh->getKeyValue(auth_hdr));
            if (v) {
                sent = v.c_str();
            } else if (code == 407) {
                // the credentials that the connection manager sends to the proxy with every request
                sent = getConnMgrProxyAuthorization(proxy_conn);
            }
            if (!sent.empty() && sent == auth_value->c_str()) {
                return false;
            }
        }

        nh->setKeyValue(auth_hdr, auth_holder.release(), xsink);
        return true;
    }

    // Set additional characters to encode in the URI path
    DLLLOCAL void setEncodeChar(const char c) {
        pct_encoding_map_t::iterator i = pct_encoding_map.find(c);
        // ignore if already in the global map
        if (i == pct_encoding_map.end()) {
            pct_encoding_set_t::iterator j = local_pct_encoding_set.find(c);
            // ignore if already in the local set
            if (j == local_pct_encoding_set.end()) {
                local_pct_encoding_set.insert(j, c);
            }
        }
    }

    DLLLOCAL static qore_httpclient_priv* get(QoreHttpClientObject& client) {
        return client.http_priv;
    }

    DLLLOCAL static const qore_httpclient_priv* get(const QoreHttpClientObject& client) {
        return client.http_priv;
    }
};

// setup default headers
// Brotli, Zstd, and LZ4 are required since Qore 3.0
#define QORE_HTTP_ACCEPT_ENCODING "br,zstd,deflate,gzip,bzip2"

// never destroyed: code run at exit can use them (qore#8518)
static QoreNeverDestroyed<header_map_t> qore_httpclient_priv_static_default_headers_storage(
    std::initializer_list<header_map_t::value_type>{
        {"Accept", "text/html"},
        {"Content-Type", "text/html"},
        {"Connection", "Keep-Alive"},
        {"User-Agent", "Qore-HTTP-Client/" PACKAGE_VERSION},
        {"Accept-Encoding", QORE_HTTP_ACCEPT_ENCODING},
    });
header_map_t& qore_httpclient_priv::static_default_headers =
    qore_httpclient_priv_static_default_headers_storage.value;

// RFC-1738: encode space, <, >, ", #, %, {, }, |, \, ^, ~, [, ], `
static QoreNeverDestroyed<qore_httpclient_priv::pct_encoding_map_t> qore_httpclient_priv_pct_encoding_map_storage(
    std::initializer_list<qore_httpclient_priv::pct_encoding_map_t::value_type>{
        {' ', "%20"},
        {'<', "%3C"},
        {'>', "%3E"},
        {'"', "%22"},
        {'#', "%23"},
        {'%', "%25"},
        {'{', "%7B"},
        {'}', "%7D"},
        {'|', "%7C"},
        {'\\', "%5C"},
        {'^', "%5E"},
        {'~', "%7E"},
        {'[', "%5B"},
        {']', "%5D"},
        {'`', "%60"},
    });
qore_httpclient_priv::pct_encoding_map_t& qore_httpclient_priv::pct_encoding_map =
    qore_httpclient_priv_pct_encoding_map_storage.value;

// static initialization
void qore_http_client_object_ops::static_init() {
    // setup static members of QoreHttpClientObject class
    method_map.insert(method_map_t::value_type("OPTIONS", true));
    // Historical compatibility: GET accepts a message body even though it
    // should not; changing this would break existing callers.
    method_map.insert(method_map_t::value_type("GET", true));
    method_map.insert(method_map_t::value_type("HEAD", false));
    method_map.insert(method_map_t::value_type("POST", true));
    method_map.insert(method_map_t::value_type("PUT", true));
    method_map.insert(method_map_t::value_type("DELETE", true));
    method_map.insert(method_map_t::value_type("TRACE", true));
    method_map.insert(method_map_t::value_type("CONNECT", true));
    // PATCH: https://tools.ietf.org/html/rfc5789
    method_map.insert(method_map_t::value_type("PATCH", true));

    header_ignore.insert("Content-Length");
}

QoreHttpClientObject::QoreHttpClientObject() : http_priv(new qore_httpclient_priv(priv)) {
}

QoreHttpClientObject::~QoreHttpClientObject() {
    // the client's unfinished poll operations can hold references to it
    http_priv->clientDestroyed();
}

void QoreHttpClientObject::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        qore_http_client_object_ops(this).cleanup(xsink);
        delete this;
    }
}

QoreObject* QoreHttpClientObject::startPollConnect(ExceptionSink* xsink, QoreObject* self) {
    return http_priv->startPollConnect(xsink, self, this);
}

QoreObject* QoreHttpClientObject::startPollSendRecv(ExceptionSink* xsink, QoreObject* self, const QoreString* method,
            const QoreString* path, const AbstractQoreNode* data_save, const void* data, size_t size,
            const QoreHashNode* headers, const QoreEncoding* enc) {
    return http_priv->startPollSendRecv(xsink, self, this, method, path, data_save, data, size, headers, enc);
}

QoreObject* QoreHttpClientObject::startPollSendRecv(ExceptionSink* xsink, QoreObject* self, const QoreString* method,
            const QoreString* path, const AbstractQoreNode* data_save, const void* data, size_t size,
            const QoreHashNode* headers, const QoreEncoding* enc, bool pre_encoded) {
    return http_priv->startPollSendRecv(xsink, self, this, method, path, data_save, data, size, headers, enc,
        pre_encoded ? 1 : 0);
}

QoreObject* QoreHttpClientObject::startPollSendAndStream(ExceptionSink* xsink, QoreObject* self,
            const QoreString* method, const QoreString* path, const AbstractQoreNode* data_save,
            const void* data, size_t size, const QoreHashNode* headers, const QoreEncoding* enc) {
    return http_priv->startPollSendAndStream(xsink, self, this, method, path, data_save, data, size, headers, enc);
}

void QoreHttpClientObject::setDefaultPort(int def_port) {
    AutoLocker al(priv->m);
    http_priv->default_port = def_port;
}

const char* QoreHttpClientObject::getDefaultPath() const {
    // setDefaultPath() writes the path under the client's lock (qore#9516); the pointer is to storage that a later
    // change of the path replaces, so a caller that may run beside such a change copies the path under the lock with
    // getDefaultPathString()
    AutoLocker al(priv->m);
    return http_priv->default_path.empty() ? 0 : http_priv->default_path.c_str();
}

const char* QoreHttpClientObject::getConnectionPath() const {
    // see getDefaultPath(): the lock is not recursive, so the fallback to the default path is read here
    AutoLocker al(priv->m);
    if (!http_priv->connection.path.empty()) {
        return http_priv->connection.path.c_str();
    }
    return http_priv->default_path.empty() ? 0 : http_priv->default_path.c_str();
}

QoreStringNode* QoreHttpClientObject::getDefaultPathString() const {
    AutoLocker al(priv->m);
    return http_priv->default_path.empty() ? nullptr : new QoreStringNode(http_priv->default_path);
}

QoreStringNode* QoreHttpClientObject::getConnectionPathString() const {
    AutoLocker al(priv->m);
    const std::string& path = http_priv->connection.path.empty() ? http_priv->default_path : http_priv->connection.path;
    return path.empty() ? nullptr : new QoreStringNode(path);
}

void qore_httpclient_set_owned_credentials(QoreHttpClientObject& client, QoreSSLCertificate* cert,
        QoreSSLPrivateKey* key, const QoreListNode* origins, ExceptionSink* xsink) {
    auto* http = qore_httpclient_priv::get(client);
    http->owned_cert = cert;
    http->owned_key = key;
    http->msock->opaque_cert = cert != nullptr;
    http->msock->opaque_key = key != nullptr;
    if (!origins) {
        return;
    }
    ConstListIterator it(origins);
    while (it.next()) {
        if (!((it.index() + 1) % 100) && qore_check_cancel(xsink, "reading TLS credential origins")) {
            return;
        }
        QoreStringDataHelper value(it.getValue());
        // the origin is a URL, which can have a password: it is not given (qore#8912)
        if (q_check_secret_no_nul(value.c_str(), value.size(), "credential origin", "HTTP client credentials",
                "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", xsink)) {
            return;
        }
        // the origin is read strictly in every URL parse mode, as a redirect origin is (setRedirectOriginUnlocked()),
        // so that only a URL that the strict reading accepts is an origin; a URL with user information after a raw
        // '#' ("https://a.example#@b.example") is refused by the parser in every mode (qore#8827, qore#9640)
        QoreURL url(value.c_str(), QURL_MODE_STRICT);
        const QoreString* scheme = url.getProtocol();
        if (!url.isValid() || !url.getHost() || !scheme
                || (qore_ascii_strcasecmp(scheme->c_str(), "https") && qore_ascii_strcasecmp(scheme->c_str(), "http"))) {
            xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "expected an absolute HTTP(S) credential origin");
            return;
        }
        con_info origin;
        bool has_port = false;
        // an origin that set_url() refuses (ex: a port that is not from 1 to 65535; qore#8710) is an invalid
        // credential origin; set_url() does not give the URL in its message
        ExceptionSink url_xsink;
        if (origin.set_url(url, has_port, &url_xsink)) {
            // copied before the exception is cleared: the helper can refer to the exception's own string
            std::string desc;
            {
                QoreStringValueHelper str(url_xsink.getExceptionDesc());
                desc = str->c_str();
            }
            url_xsink.clear();
            xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "invalid credential origin: %s",
                desc.c_str());
            return;
        }
        if (origin.host != url.getHost()->c_str()) {
            xsink->raiseException("HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "ambiguous credential origin host");
            return;
        }
        origin.ssl = !qore_ascii_strcasecmp(scheme->c_str(), "https");
        if (!has_port && !origin.is_unix) {
            origin.port = origin.ssl ? 443 : 80;
        }
        http->additional_credential_origins.push_back(std::move(origin));
    }
}

void qore_httpclient_set_connection_path(QoreHttpClientObject& client, const char* path, ExceptionSink* xsink) {
    auto* http = qore_httpclient_priv::get(client);
    SafeLocker sl(http->msock->m);
    if (http->owned_origin && path && *path) {
        QoreUriReference ref;
        ref.parse(path, strlen(path), xsink);
        if (*xsink) {
            return;
        }
        if (ref.has_scheme || ref.has_authority) {
            HttpRequestTarget target;
            QoreString url(path);
            if (!http->resolveRequestUrlUnlocked(xsink, url, target)) {
                http->connection.path = target.target;
            }
            return;
        }
    }
    http->connection.path = path ? path : "";
}

void QoreHttpClientObject::setConnectionPath(const char* path) {
    ExceptionSink xsink;
    qore_httpclient_set_connection_path(*this, path, &xsink);
}

void QoreHttpClientObject::setDefaultPath(const char* def_path) {
    // issue #2610: assigning a std::string a nullptr causes a crash
    // issue #9291: written under the client's lock, as the request snapshots read it under that lock
    std::string path = def_path ? def_path : "";
    AutoLocker al(http_priv->msock->m);
    http_priv->default_path = std::move(path);
}

void QoreHttpClientObject::setTimeout(int to) {
    AutoLocker al(priv->m);
    if (http_priv->timeout != to) {
        http_priv->timeout = to;
        http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9664)
    }
}

int QoreHttpClientObject::getTimeout() const {
    AutoLocker al(priv->m);
    return http_priv->timeout;
}

void QoreHttpClientObject::setEncoding(const QoreEncoding* qe) {
    http_priv->setEncoding(qe);
}

const QoreEncoding* QoreHttpClientObject::getEncoding() const {
    return http_priv->getEncoding();
}

// reads the file of the ssl_cert_path or ssl_key_path option; an error keeps the code (and the error number) of the
// open or the read, but its description names the option and the cause, never the path, which is a path of the
// system that runs the client (qore#9124)
static int qore_http_client_read_tls_file(const char* opt, const char* path, QoreString& pem,
        ExceptionSink* xsink) {
    ExceptionSink file_xsink;
    {
        QoreFile f;
        if (!f.open2(&file_xsink, path)) {
            f.read(pem, -1, &file_xsink);
        }
    }
    if (!file_xsink) {
        return 0;
    }
    std::string err;
    {
        QoreStringValueHelper err_str(file_xsink.getExceptionErr());
        err = err_str->c_str();
    }
    QoreValue arg = file_xsink.getExceptionArg();
    bool have_errno = arg.getType() == NT_INT;
    int en = have_errno ? (int)arg.getAsBigInt() : 0;
    file_xsink.clear();
    if (have_errno) {
        xsink->raiseErrnoException(err.c_str(), en, "the file of the \"%s\" option cannot be read", opt);
    } else {
        xsink->raiseException(err.c_str(), "the file of the \"%s\" option cannot be read: %s", opt, err.c_str());
    }
    return -1;
}

// gets the value of a boolean HTTPClient option, which must be a boolean value (qore#8875), as a bool location option
// of the FileLocationHandler module (qore#8897): a bool, an int (0 is false, any other value true) or a string that
// is a boolean value (see qore_string_parse_bool_strict()); any other string, including an empty one, and a value of
// any other type raise an error instead of being taken as a boolean value, which, for ssl_verify_cert, set the TLS
// verification of the server (an empty list or hash or 0.0 turned it off); the error names the option and, for a
// value of another type, the type, but never the value, as it can be a credential
static int qore_http_client_get_bool_option(QoreValue n, const char* key, bool& rv, ExceptionSink* xsink) {
    assert(!n.isNothing());
    switch (n.getType()) {
        case NT_BOOLEAN:
            rv = n.getAsBool();
            return 0;

        case NT_INT:
            rv = n.getAsBigInt() != 0;
            return 0;

        case NT_STRING: {
            // a string that is not valid in its encoding is not a boolean value: it is not converted, so that the
            // error is the option error and not that of the conversion (qore#8875); the value can be an inline short
            // string, which has no node (qore#7038)
            QoreStringValueHelper val(n);
            if (qore_string_encoding_valid(**val)) {
                // in UTF-8, which is ASCII-compatible, for the parser
                QoreStringValueHelper str(n, QCS_UTF8, xsink);
                if (*xsink) {
                    return -1;
                }
                if (!qore_string_parse_bool_strict(str->c_str(), str->size(), rv)) {
                    return 0;
                }
            }
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the \"%s\" option was passed a string that is not a "
                "boolean value; expecting for example \"true\", \"false\", \"yes\", \"no\", \"1\" or \"0\"", key);
            return -1;
        }

        default:
            break;
    }
    xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the \"%s\" option was passed a value of type \"%s\", which is "
        "not a boolean value; expecting a bool, an int or a string such as \"true\", \"false\", \"yes\", \"no\", "
        "\"1\" or \"0\"", key, n.getTypeName());
    return -1;
}

// sets a boolean HTTPClient option if it is given; any value that is not a boolean value raises an error, as for the
// TLS options (qore#9045)
static int qore_http_client_set_bool_option(const QoreHashNode* opts, const char* key, bool& var,
        ExceptionSink* xsink) {
    QoreValue n = opts->getKeyValue(key);
    return n.isNothing() ? 0 : qore_http_client_get_bool_option(n, key, var, xsink);
}

//! Sets the TLS verification mode of a new client's socket, which no other thread uses yet
/** @return 0 for OK, -1 if the mode was not set (exception raised): the client must not be used then
*/
static int qore_http_client_set_verify_mode(QoreSocket& sock, int mode, ExceptionSink* xsink) {
    return qore_socket_private::get(sock)->setSslVerifyMode(mode, xsink);
}

int QoreHttpClientObject::setOptions(const QoreHashNode* opts, ExceptionSink* xsink) {
    // process new protocols
    QoreValue n = opts->getKeyValue("protocols");

    if (n.getType() == NT_HASH) {
        const QoreHashNode* h = n.get<const QoreHashNode>();
        ConstHashIterator hi(h);
        while (hi.next()) {
            const QoreValue v = hi.get();
            qore_type_t vtype = v.getType();
            if (vtype != NT_HASH && vtype != NT_INT) {
                xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "value of protocol hash key '%s' is not a hash or "
                    "an int", hi.getKey());
                return -1;
            }
            bool need_ssl = false;
            int need_port;
            if (vtype == NT_INT) {
                need_port = (int)v.getAsBigInt();
            } else {
                const QoreHashNode* vh = v.get<const QoreHashNode>();
                need_port = (int)vh->getKeyValue("port").getAsBigInt();
                if (!need_port) {
                    xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "'port' key in protocol hash key '%s' is "
                        "missing or zero", hi.getKey());
                    return -1;
                }
                // the ssl key must be a boolean value, as ssl_verify_cert (qore#9017); without it, the protocol
                // does not use TLS
                QoreValue ssl = vh->getKeyValue("ssl");
                if (!ssl.isNothing()) {
                    QoreStringMaker key("protocols.%s.ssl", hi.getKey());
                    if (qore_http_client_get_bool_option(ssl, key.c_str(), need_ssl, xsink)) {
                        return -1;
                    }
                }
            }
            http_priv->addProtocolUnlocked(hi.getKey(), make_protocol(need_port, need_ssl));
        }
    }

    n = opts->getKeyValue("max_redirects");
    if (!n.isNothing())
        http_priv->max_redirects = (int)n.getAsBigInt();

    n = opts->getKeyValue("default_port");
    if (!n.isNothing()) {
        http_priv->default_port = (int)n.getAsBigInt();
    } else {
        http_priv->default_port = HTTPCLIENT_DEFAULT_PORT;
    }

    // check proxy option: NOTHING/NULL means no proxy; any non-string is rejected without showing its value;
    // an empty string "" keeps its released behaviour (HTTP-CLIENT-URL-ERROR) (qore#9707)
    n = opts->getKeyValue("proxy");
    if (!n.isNullOrNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting a string as the value for the \"proxy\" "
                "key in the options hash; got type \"%s\" instead", n.getTypeName());
            return -1;
        }
        // a URL in an encoding whose delimiters are other bytes (EBCDIC, UTF-16) is parsed as text in UTF-8, as its
        // bytes would be read as a host name holding the user information, which the errors of the connection give;
        // a URL in an encoding whose ASCII characters are ASCII bytes is parsed as bytes, as in release 2.2.1
        // (qore#9022); a URL that is not valid in its encoding is refused without its text
        // read with QoreStringValueHelper: an inline short string has no QoreStringNode (issue #7038)
        QoreStringValueHelper val(n);
        std::string str;
        bool converted;
        if (!q_url_wire_text(**val, str, converted, xsink)) {
            if (!*xsink) {
                xsink->raiseException("HTTP-CLIENT-URL-ERROR", "proxy URL cannot be parsed: it is not valid in its "
                    "encoding");
            }
            return -1;
        }
        if (!converted) {
            str.assign(val->c_str(), val->size());
        }
        // a URL would be parsed cut at a NUL character, and its host is sent in the Host header, where a CR or LF
        // would start another header; it is not shown, as it can contain a password
        if (q_check_http_string(**val, "proxy URL", "URLs", "HTTP-CLIENT-URL-ERROR", true, xsink, false)
            || http_priv->setProxyUrlUnlocked(str.c_str(), xsink, converted ? QCS_UTF8 : val->getEncoding())) {
            return -1;
        }
    }

    // parse url option if present
    n = opts->getKeyValue("url");
    if (n.getType() == NT_STRING) {
        // a URL in an encoding whose delimiters are other bytes (EBCDIC, UTF-16) is parsed as text in UTF-8, as its
        // bytes would be read as a host name holding the user information, which the errors of the connection give;
        // a URL in an encoding whose ASCII characters are ASCII bytes is parsed as bytes, as in release 2.2.1
        // (qore#9022); a URL that is not valid in its encoding is refused without its text
        // read with QoreStringValueHelper: an inline short string has no QoreStringNode (issue #7038)
        QoreStringValueHelper val(n);
        std::string str;
        bool converted;
        if (!q_url_wire_text(**val, str, converted, xsink)) {
            if (!*xsink) {
                xsink->raiseException("HTTP-CLIENT-URL-ERROR", "URL cannot be parsed: it is not valid in its encoding");
            }
            return -1;
        }
        if (!converted) {
            str.assign(val->c_str(), val->size());
        }
        // a URL would be parsed cut at a NUL character, and its host is sent in the Host header, where a CR or LF
        // would start another header; it is not shown, as it can contain a password
        if (q_check_http_string(**val, "URL", "URLs", "HTTP-CLIENT-URL-ERROR", true, xsink, false)
            || http_priv->setUrlUnlocked(str.c_str(), xsink, converted ? QCS_UTF8 : val->getEncoding())) {
            return -1;
        }
    }

    // set username and password, if applicable
    if (http_priv->connection.username.empty() && http_priv->connection.password.empty()) {
        n = opts->getKeyValue("username");
        if (n.getType() == NT_STRING) {
            const QoreValue p = opts->getKeyValue("password");
            if (p.getType() == NT_STRING) {
                QoreStringValueHelper user(n);
                QoreStringValueHelper pass(p);
                // they are sent as C strings, which would be cut at a NUL character, and are written to the header of
                // an authorization (qore#9093); the password is not shown
                if (q_check_http_string(*user, "user name", "user names", "HTTP-CLIENT-OPTION-ERROR", false, xsink)
                    || q_check_http_string(*pass, "password", "passwords", "HTTP-CLIENT-OPTION-ERROR", true,
                        xsink)) {
                    return -1;
                }
                http_priv->setUserPassword(user->c_str(), pass->c_str());
            }
        }
    }

    n = opts->getKeyValue("default_path");
    if (n.getType() == NT_STRING) {
        QoreStringValueHelper str(n);
        // the path is sent as a C string, which would be cut at a NUL character
        if (q_check_secret_no_nul(str->c_str(), str->size(), "default path", "HTTP request targets",
                "HTTP-CLIENT-OPTION-ERROR", xsink)) {
            return -1;
        }
        http_priv->default_path = str->c_str();
    }

    // set default timeout if given in option hash - accept relative date/time values as well as integers
    n = opts->getKeyValue("timeout");
    if (!n.isNothing()) {
        http_priv->timeout = get_ms_zero(n);
    }

    n = opts->getKeyValue("http_version");
    if (!n.isNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string version ('auto', '1.0', '1.1', "
                "'2.0', '3.0') as value for the \"http_version\" key in the options hash");
            return -1;
        }
        QoreStringValueHelper str(n);
        // the version is checked as a C string, which would be cut at a NUL character
        if (q_check_no_nul(str->c_str(), str->size(), "HTTP version", "HTTP versions", "HTTP-CLIENT-OPTION-ERROR",
                xsink)
            || setHTTPVersion(str->c_str(), xsink)) {
            return -1;
        }
    }

    n = opts->getKeyValue("http3_mode");
    if (!n.isNothing()) {
        if (n.getType() == NT_STRING) {
            QoreStringValueHelper str(n);
            // the mode is compared as a C string, which would be cut at a NUL character
            if (q_check_no_nul(str->c_str(), str->size(), "HTTP/3 mode", "HTTP/3 modes", "HTTP-CLIENT-OPTION-ERROR",
                    xsink)) {
                return -1;
            }
            int mode = parseHttp3ModeString(str->c_str());
            if (mode < 0) {
                xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "invalid http3_mode value '%s'; "
                    "valid values are: 'disabled', 'auto', 'required'", str->c_str());
                return -1;
            }
            http_priv->http3_mode = mode;
        } else if (n.getType() == NT_INT) {
            int mode = (int)n.getAsBigInt();
            if (mode < HTTP3_MODE_DISABLED || mode > HTTP3_MODE_REQUIRED) {
                xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "invalid http3_mode value %d; "
                    "valid values are: 0 (disabled), 1 (auto), 2 (required)", mode);
                return -1;
            }
            http_priv->http3_mode = mode;
        } else {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string or int for the "
                "\"http3_mode\" key in the options hash");
            return -1;
        }
    }

    n = opts->getKeyValue("headers");
    if (!n.isNothing()) {
        if (n.getType() != NT_HASH) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting hash of headers as value for the "
                "\"headers\" key in the options hash");
            return -1;
        }
        // the values are sent as C strings, which would be cut at a NUL character; a name is an ASCII HTTP token and
        // not a pseudo-header field, as for the headers of a request (see getRequestHeaders())
        if (q_check_http_header_values(n.get<const QoreHashNode>(), "HTTP-CLIENT-OPTION-ERROR", xsink,
                QHNR_TOKEN_NO_PSEUDO)) {
            return -1;
        }
        addDefaultHeaders(n.get<const QoreHashNode>());
    }

    n = opts->getKeyValue("sensitive_headers");
    if (!n.isNothing()) {
        std::vector<std::string> parsed;
        if (qore_httpclient_priv::parseSensitiveHeaders(n, parsed, xsink)) {
            return -1;
        }
        http_priv->addSensitiveHeaderNames(parsed);
    }

    n = opts->getKeyValue("event_queue");
    if (n.getType() == NT_OBJECT) {
        const QoreObject* o = n.get<const QoreObject>();
        Queue* q = static_cast<Queue*>(o->getReferencedPrivateData(CID_QUEUE, xsink));
        if (*xsink)
            return -1;

        if (q) { // pass reference from QoreObject::getReferencedPrivateData() to function
            http_priv->setEventQueueUnlocked(xsink, q, QoreValue(), false);
        }
    }

    n = opts->getKeyValue("connect_timeout");
    if (!n.isNothing()) {
        http_priv->connect_timeout_ms = (int)get_ms_zero(n);
    }

    if (http_priv->connection.path.empty() && !http_priv->default_path.empty()) {
        http_priv->connection.path = http_priv->default_path;
    }

    // additional HTTP methods for customized extensions like WebDAV
    n = opts->getKeyValue("additional_methods");
    if (!n.isNothing()) {
        if (n.getType() != NT_HASH) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "Option \"additional_methods\" requires a hash as a "
                "value; got: %s", n.getTypeName());
            return -1;
        }
        ConstHashIterator hi(n.get<const QoreHashNode>());
        while (hi.next()) {
            // no value means that the method takes no message body, as before
            bool has_body = false;
            if (!hi.get().isNothing()) {
                std::string key = "additional_methods.";
                key += hi.getKey();
                if (qore_http_client_get_bool_option(hi.get(), key.c_str(), has_body, xsink)) {
                    return -1;
                }
            }
            http_priv->addHttpMethod(hi.getKey(), has_body);
        }
    }

    // issue #3693: assume HTTP encoding
    n = opts->getKeyValue("assume_encoding");
    if (!n.isNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string as value for the \"assume_encoding\" "
                "key in the options hash; got type \"%s\" instead", n.getTypeName());
            return -1;
        }
        QoreStringValueHelper val(n);
        qore_socket_private::get(*priv->socket)->setAssumedEncoding(!val->empty() ? val->c_str() : nullptr);
    }

    n = priv->opaque_cert ? QoreValue() : opts->getKeyValue("ssl_cert_data");
    if (n) {
        SimpleRefHolder<QoreSSLCertificate> cert;
        if (n.getType() == NT_BINARY) {
            cert = new QoreSSLCertificate(n.get<const BinaryNode>(), xsink);
            if (*xsink) {
                return -1;
            }
        } else if (n.getType() == NT_STRING) {
            QoreStringValueHelper cert_str(n);
            cert = new QoreSSLCertificate(*cert_str, xsink);
            if (*xsink) {
                return -1;
            }
        } else {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting \"string\" or \"binary\" value assigned to "
                "\"ssl_cert_data\" HTTPClient option; got type \"%s\" instead", n.getTypeName());
            return -1;
        }

        assert(!priv->cert);
        priv->cert = cert.release();
    } else {
        n = priv->opaque_cert ? QoreValue() : opts->getKeyValue("ssl_cert_path");
        if (!n.isNothing()) {
            if (n.getType() != NT_STRING) {
                xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string filename as value for the "
                    "\"ssl_cert_path\" key in the options hash; got type \"%s\" instead", n.getTypeName());
                return -1;
            }
            QoreStringValueHelper path(n);
            if (q_check_path(**path, "HTTP-CLIENT-OPTION-ERROR", xsink)) {
                return -1;
            }
            // a method of a lent object (a capability frame, qore#7052) lends nothing here: the file is opened for
            // the code that the object was lent to, which can be restricted (qore#7052 follow-up)
            if (runtime_check_parse_option(PO_NO_FILESYSTEM) || qore_caller_lent_to_restricts_domain(QDOM_FILESYSTEM)) {
                xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "the ssl_cert_path option requires filesystem access "
                    "in the current Program and its caller");
                return -1;
            }

            // read in certificate file and set the certificate
            QoreString pem;
            if (qore_http_client_read_tls_file("ssl_cert_path", path->c_str(), pem, xsink)) {
                return -1;
            }

            SimpleRefHolder<QoreSSLCertificate> cert(new QoreSSLCertificate(&pem, xsink));
            if (*xsink) {
                return -1;
            }

            assert(!priv->cert);
            priv->cert = cert.release();
        }
    }

    std::string key_password_storage;
    const char* key_password = nullptr;
    n = opts->getKeyValue("ssl_key_password");
    if (!n.isNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string value for the \"ssl_key_password\" "
                "key in the options hash; got type \"%s\" instead", n.getTypeName());
            return -1;
        }
        QoreStringValueHelper pass(n);
        key_password_storage = pass->c_str();
        key_password = key_password_storage.c_str();
    }

    n = priv->opaque_key ? QoreValue() : opts->getKeyValue("ssl_key_data");
    if (n) {
        SimpleRefHolder<QoreSSLPrivateKey> pk;
        if (n.getType() == NT_BINARY) {
            // no private key possible with keys in DER format
            pk = new QoreSSLPrivateKey(n.get<const BinaryNode>(), xsink);
            if (*xsink) {
                return -1;
            }
        } else if (n.getType() == NT_STRING) {
            QoreStringValueHelper key_str(n);
            pk = new QoreSSLPrivateKey(*key_str, key_password, xsink);
            if (*xsink) {
                return -1;
            }
        } else {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting \"string\" or \"binary\" value assigned to "
                "\"ssl_key_data\" HTTPClient option; got type \"%s\" instead", n.getTypeName());
            return -1;
        }

        assert(!priv->pk);
        priv->pk = pk.release();
    } else {
        n = priv->opaque_key ? QoreValue() : opts->getKeyValue("ssl_key_path");
        if (!n.isNothing()) {
            if (n.getType() != NT_STRING) {
                xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting string filename as value for the "
                    "\"ssl_key_path\" key in the options hash; got type \"%s\" instead", n.getTypeName());
                return -1;
            }
            QoreStringValueHelper path(n);
            if (q_check_path(**path, "HTTP-CLIENT-OPTION-ERROR", xsink)) {
                return -1;
            }
            // a method of a lent object (a capability frame, qore#7052) lends nothing here: the file is opened for
            // the code that the object was lent to, which can be restricted (qore#7052 follow-up)
            if (runtime_check_parse_option(PO_NO_FILESYSTEM) || qore_caller_lent_to_restricts_domain(QDOM_FILESYSTEM)) {
                xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "the ssl_key_path option requires filesystem access "
                    "in the current Program and its caller");
                return -1;
            }

            // read in private key file and set the private key
            QoreString pem;
            if (qore_http_client_read_tls_file("ssl_key_path", path->c_str(), pem, xsink)) {
                return -1;
            }

            SimpleRefHolder<QoreSSLPrivateKey> pk(new QoreSSLPrivateKey(&pem, key_password, xsink));
            if (*xsink) {
                return -1;
            }

            assert(!priv->pk);
            priv->pk = pk.release();
        }
    }

    // ssl_verify_cert: True = verify the server, False = do not verify it; without it, the connections follow the
    // process-wide TLS verification mode (qore#8721)
    // the value must be a boolean value: a bool, an int or a boolean string (qore#8875)
    bool have_verify_cert = false;
    bool verify_cert = false;
    n = opts->getKeyValue("ssl_verify_cert");
    if (!n.isNothing()) {
        if (qore_http_client_get_bool_option(n, "ssl_verify_cert", verify_cert, xsink)) {
            return -1;
        }
        have_verify_cert = true;
        if (qore_http_client_set_verify_mode(*priv->socket, verify_cert ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, xsink)) {
            return -1;
        }
    }

    // ssl_pinned_cert: the certificate pinned for the server, as an SSLCertificate object, in PEM format or as DER
    // binary; it takes precedence over the verification settings (qore#8723)
    n = opts->getKeyValue("ssl_pinned_cert");
    if (!n.isNothing()) {
        std::string der;
        if (q_ssl_get_pinned_cert_der(n, der, "HTTP-CLIENT-OPTION-ERROR", "the \"ssl_pinned_cert\" option",
                xsink)) {
            return -1;
        }
        qore_socket_private::get(*priv->socket)->setSslPinnedCert(std::move(der));
    }

    // the CA certificates that the server certificate is verified against instead of the default CAs; under a sandbox
    // policy, they are read now, into a trust store, so that no file is read by its name when a connection is
    // verified (qore#7518)
    std::string policy_ca_file, policy_ca_path;
    bool policy_ca = false;
    // true if CA certificates to verify the server against are given
    bool have_ca = false;
    for (const char* key : {"ssl_ca_file", "ssl_ca_path"}) {
        n = opts->getKeyValue(key);
        if (n.isNothing()) {
            continue;
        }
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting a string value for the \"%s\" key in the "
                "options hash; got type \"%s\" instead", key, n.getTypeName());
            return -1;
        }
        // the value can be an inline short string, which has no node (issue #7038)
        QoreStringValueHelper path_str(n);
        if (q_check_path(**path_str, "HTTP-CLIENT-OPTION-ERROR", xsink)) {
            return -1;
        }
        const char* path = path_str->c_str();
        // as for the client certificate and key paths: the code that calls the code that creates the client counts,
        // also through the method of a lent object (qore#7052)
        if (runtime_check_parse_option(PO_NO_FILESYSTEM) || qore_caller_lent_to_restricts_domain(QDOM_FILESYSTEM)) {
            xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "the \"%s\" option requires filesystem access in the "
                "current Program and its caller", key);
            return -1;
        }
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh && !smh->checkFilesystemAccess(path, QSEC_READ, xsink)) {
            return -1;
        }
        if (*path) {
            have_ca = true;
        }
        if (smh) {
            policy_ca = true;
            (!strcmp(key, "ssl_ca_file") ? policy_ca_file : policy_ca_path) = path;
            continue;
        }
        // CA locations to read by name replace any read under a sandbox policy
        qore_socket_private::get(*priv->socket)->setSslCaTrustStore(nullptr, nullptr, nullptr);
        if (!strcmp(key, "ssl_ca_file")) {
            qore_socket_private::get(*priv->socket)->ssl_ca_file = path;
        } else {
            qore_socket_private::get(*priv->socket)->ssl_ca_path = path;
        }
    }

    if (policy_ca) {
        QoreSSLTrustStore* ts = QoreSSLTrustStore::fromCaLocations(
            policy_ca_file.empty() ? nullptr : policy_ca_file.c_str(),
            policy_ca_path.empty() ? nullptr : policy_ca_path.c_str(), xsink);
        if (!ts) {
            return -1;
        }
        // the socket takes a reference of its own; it is used when no trust store is set
        qore_socket_private::get(*priv->socket)->setSslCaTrustStore(ts,
            policy_ca_file.empty() ? nullptr : policy_ca_file.c_str(),
            policy_ca_path.empty() ? nullptr : policy_ca_path.c_str());
        ts->deref();
    }

    // an in-memory trust store, which takes precedence over the CA locations (qoretechnologies/qore#7248)
    n = opts->getKeyValue("ssl_trust_store");
    if (!n.isNothing()) {
        QoreSSLTrustStore* ts = nullptr;
        if (n.getType() == NT_OBJECT && n.get<const QoreObject>()->getClass(CID_SSLTRUSTSTORE)) {
            ts = reinterpret_cast<QoreSSLTrustStore*>(const_cast<QoreObject*>(n.get<const QoreObject>())
                ->getReferencedPrivateData(CID_SSLTRUSTSTORE, xsink));
            if (*xsink) {
                return -1;
            }
        }
        if (!ts) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting an SSLTrustStore object for the "
                "\"ssl_trust_store\" key in the options hash; got type \"%s\" instead", n.getFullTypeName());
            return -1;
        }
        // the socket takes a reference of its own
        qore_socket_private::get(*priv->socket)->setSslTrustStore(ts);
        ts->deref();
        have_ca = true;
    }

    // CA certificates, in any form, verify the server's certificate: they imply verification unless ssl_verify_cert is
    // given as False, so that they are not ignored with the process-wide mode TlsVerifyMode::Tolerant
    if (have_ca && !have_verify_cert) {
        if (qore_http_client_set_verify_mode(*priv->socket, SSL_VERIFY_PEER, xsink)) {
            return -1;
        }
    }

    if (qore_http_client_set_bool_option(opts, "error_passthru", http_priv->error_passthru, xsink)) {
        return -1;
    }

    if (qore_http_client_set_bool_option(opts, "redirect_passthru", http_priv->redirect_passthru, xsink)) {
        return -1;
    }

    if (qore_http_client_set_bool_option(opts, "encoding_passthru", http_priv->encoding_passthru, xsink)) {
        return -1;
    }

    // the fields of a response are given under "headers" and "trailers", and also at the top level unless this
    // option is False (qore#6811)
    n = opts->getKeyValue("http_fields_at_top_level");
    if (!n.isNothing()) {
        // only the hash given to the caller changes: the client's own reading of a response uses the fields at the
        // top level, so the setting of the client's socket is not changed
        bool at_top_level;
        if (qore_http_client_get_bool_option(n, "http_fields_at_top_level", at_top_level, xsink)) {
            return -1;
        }
        http_priv->http_fields_at_top_level.store(at_top_level, std::memory_order_relaxed);
    }

    n = opts->getKeyValue("max_response_body_size");
    if (!n.isNothing()) {
        int64 max_size = n.getAsBigInt();
        if (max_size < 0) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the value of the \"max_response_body_size\" option "
                "must not be negative (value passed: %lld)", (long long)max_size);
            return -1;
        }
        http_priv->setMaxResponseBodySizeUnlocked(max_size);
    }

    n = opts->getKeyValue("max_response_body_size_limit");
    if (!n.isNothing()) {
        int64 limit = n.getAsBigInt();
        if (limit <= 0) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the value of the \"max_response_body_size_limit\" "
                "option must be positive (value passed: %lld)", (long long)limit);
            return -1;
        }
        http_priv->limitMaxResponseBodySizeUnlocked(limit);
    }

    if (qore_http_client_set_bool_option(opts, "pre_encoded_urls", http_priv->pre_encoded_urls, xsink)) {
        return -1;
    }

    // issue #4773: allow the set of automatically-percent-encoded characters to be expanded
    n = opts->getKeyValue("encode_chars");
    if (!n.isNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting a string as the value for the "
                "\"encode_chars\" key in the options hash; got type \"%s\" instead", n.getTypeName());
            return -1;
        }
        QoreStringValueHelper chars(n);
        for (size_t i = 0, e = chars->size(); i < e; ++i) {
            http_priv->setEncodeChar(chars->c_str()[i]);
        }
    }

    // issue #3978: allow the output encoding to be set as an option
    n = opts->getKeyValue("encoding");
    if (!n.isNothing()) {
        if (n.getType() != NT_STRING) {
            xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "expecting a string encoding as the value for the "
                "\"encoding\" key in the options hash; got type \"%s\" instead", n.getTypeName());
            return -1;
        }
        QoreStringValueHelper enc_str(n);
        const QoreEncoding* enc = QEM.findCreate(*enc_str);
        priv->socket->setEncoding(enc);
        http_priv->enc = enc;
    }

    if ((http_priv->owned_cert || http_priv->owned_key) && !http_priv->owned_origin) {
        auto origin = std::make_unique<con_info>(http_priv->connection.port);
        origin->host = http_priv->connection.host;
        origin->is_unix = http_priv->connection.is_unix;
        origin->ssl = http_priv->connection.ssl;
        http_priv->owned_origin = std::move(origin);
    }
    return 0;
}

void QoreHttpClientObject::setConnectTimeout(int ms) {
    int clamped = ms < 0 ? -1 : ms;
    SafeLocker sl(priv->m);
    if (http_priv->connect_timeout_ms != clamped) {
        http_priv->connect_timeout_ms = clamped;
        http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9664)
    }
}

int QoreHttpClientObject::getConnectTimeout() const {
    AutoLocker al(priv->m);
    return http_priv->connect_timeout_ms;
}

void QoreHttpClientObject::setUseConnectionManager(bool) {
    // Retained for source compatibility. Synchronous HTTPClient I/O now
    // delegates through the async connection manager wherever the API
    // contract allows it, so disabling the manager is no longer supported.
}

bool QoreHttpClientObject::getUseConnectionManager() const {
    return true;
}

int QoreHttpClientObject::setURL(const char* str, ExceptionSink* xsink) {
    qore_socket_private* close_priv = nullptr;
    int rc;
    {
        SafeLocker sl(priv->m);
        rc = http_priv->setUrlUnlocked(str, xsink);
        if (!rc && !http_priv->proxy_connection.has_url()) {
            close_priv = http_priv->disconnect_unlocked_prepare_close();
        }
    }
    qore_httpclient_priv::closeReferencedSocket(close_priv);
    return rc;
}

QoreStringNode* QoreHttpClientObject::getUrl(int64 code) {
    SafeLocker sl(priv->m);
    if (!http_priv->connection.has_url()) {
        return nullptr;
    }
    return http_priv->connection.get_url(code);
}

int QoreHttpClientObject::setHTTPVersion(const char* version, ExceptionSink* xsink) {
    int rc = 0;
    SafeLocker sl(priv->m);
    if (!strcmp(version, "1.0")) {
        http_priv->http11 = false;
        http_priv->http2_mode = HTTP2_MODE_DISABLED;
        http_priv->http3_mode = HTTP3_MODE_DISABLED;
    } else if (!strcmp(version, "1.1")) {
        http_priv->http11 = true;
        http_priv->http2_mode = HTTP2_MODE_DISABLED;
        http_priv->http3_mode = HTTP3_MODE_DISABLED;
    } else if (!qore_ascii_strcasecmp(version, "auto")) {
        http_priv->http11 = true;
        http_priv->http2_mode = HTTP2_MODE_AUTO;
        // ALPN protocols are set at connect time based on both object mode and global mode
    } else if (!strcmp(version, "2.0") || !strcmp(version, "2")) {
        http_priv->http11 = true;
        http_priv->http2_mode = HTTP2_MODE_REQUIRED;
        http_priv->http3_mode = HTTP3_MODE_DISABLED;
        // ALPN protocols are set at connect time based on both object mode and global mode
    } else if (!strcmp(version, "3.0") || !strcmp(version, "3")) {
        http_priv->http11 = true;
        http_priv->http2_mode = HTTP2_MODE_DISABLED;
        http_priv->http3_mode = HTTP3_MODE_REQUIRED;
    } else {
        xsink->raiseException("HTTP-VERSION-ERROR", "only 'auto', '1.0', '1.1', '2.0', '2', '3.0', '3' are "
            "valid (value passed: '%s')", version);
        rc = -1;
    }
    return rc;
}

const char* QoreHttpClientObject::getHTTPVersion() const {
    AutoLocker al(priv->m);
    // Return the configured version, not the active version
    if (http_priv->http3_mode == HTTP3_MODE_REQUIRED) {
        return "3.0";
    }
    switch (http_priv->http2_mode) {
        case HTTP2_MODE_AUTO:
            return "auto";
        case HTTP2_MODE_REQUIRED:
            return "2.0";
        default:
            return http_priv->http11 ? "1.1" : "1.0";
    }
}

void QoreHttpClientObject::setHTTP11(bool val) {
    AutoLocker al(priv->m);
    http_priv->http11 = val;
}

bool QoreHttpClientObject::isHTTP11() const {
    AutoLocker al(priv->m);
    return http_priv->http11;
}

bool QoreHttpClientObject::isHttp2Enabled() const {
    return http_priv->http2_mode != HTTP2_MODE_DISABLED;
}

void QoreHttpClientObject::setHttp2Enabled(bool enable) {
    // Map old API to new http2_mode
    http_priv->http2_mode = enable ? HTTP2_MODE_AUTO : HTTP2_MODE_DISABLED;
    // ALPN protocols are set at connect time based on both object mode and global mode
    // This allows the global mode to override the object setting at runtime
}

void QoreHttpClientObject::setHttp2Mode(int mode, ExceptionSink* xsink) {
    if (mode < HTTP2_MODE_DISABLED || mode > HTTP2_MODE_H2C_UPGRADE) {
        xsink->raiseException("HTTP2-MODE-ERROR", "invalid HTTP/2 mode %d; valid modes are: 0 (disabled), "
            "1 (auto), 2 (required), 3 (h2c-direct), 4 (h2c-upgrade)", mode);
        return;
    }
    http_priv->http2_mode = mode;
    // ALPN protocols are set at connect time based on both object mode and global mode
    // This allows the global mode to override the object setting at runtime
}

int QoreHttpClientObject::getHttp2Mode() const {
    return http_priv->http2_mode;
}

void QoreHttpClientObject::setHttp3Mode(int mode, ExceptionSink* xsink) {
    if (mode < HTTP3_MODE_DISABLED || mode > HTTP3_MODE_REQUIRED) {
        xsink->raiseException("HTTP3-MODE-ERROR", "invalid HTTP/3 mode %d; valid modes are: 0 (disabled), "
            "1 (auto), 2 (required)", mode);
        return;
    }
    // NOTE: Setting to DISABLED does not disconnect an active QUIC session;
    // the mode change takes effect on the next request cycle when the existing
    // connection drops or the caller explicitly calls disconnect().
    http_priv->http3_mode = mode;
}

int QoreHttpClientObject::getHttp3Mode() const {
    return http_priv->http3_mode;
}

bool QoreHttpClientObject::isHttp3Active() const {
    return http_priv->http3_active;
}

int QoreHttpClientObject::getPollableDescriptor() const {
    return QoreSocketObject::getPollableDescriptor();
}

bool QoreHttpClientObject::isHttp2Active() const {
    if (http_priv->http2_active) {
        return true;
    }
    // For NEGOTIATE clients, @c http2_active may not have been refreshed
    // yet — the poll API's @c goalReached() can return true the moment
    // the Future resolves, so a caller that checks goalReached() before
    // making the last @c continuePoll() call never runs the refresh at
    // QoreHttpClientObject.cpp:8120-8143.  We need a reliable signal
    // that doesn't depend on live pool state: @c hasProtocolInPool(H2)
    // becomes false as soon as the H2 connection is evicted (e.g., the
    // server closes the connection after sending the response, as the
    // Http2.qtest poll test does), which races with the
    // @c isHttp2Active() check.  @c hasEverObservedProtocol() is sticky
    // — it answers "did this manager ever pool an H2 connection?",
    // which is what callers actually mean by "is HTTP/2 active?"
    std::shared_ptr<HttpClientConnectionManagerBase> mgr = http_priv->getConnMgrIfPresent();
    if (mgr) {
        const auto& opts = mgr->getOptions();
        if (opts.protocol == HttpClientProtocol::NEGOTIATE) {
            return mgr->hasEverObservedProtocol(HttpClientProtocol::H2);
        }
    }
    return false;
}

QoreHashNode* QoreHttpClientObject::getHttp2Settings() const {
    if (!http_priv->http2_active) {
        return nullptr;
    }
    // Return current HTTP/2 settings
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    rv->setKeyValue("header_table_size", 4096, nullptr);
    rv->setKeyValue("enable_push", true, nullptr);
    rv->setKeyValue("max_concurrent_streams", 100, nullptr);
    rv->setKeyValue("initial_window_size", 65535, nullptr);
    rv->setKeyValue("max_frame_size", 16384, nullptr);
    return rv.release();
}

void QoreHttpClientObject::setHttp2Settings(const QoreHashNode* settings, ExceptionSink* xsink) {
    // HTTP/2 settings will be applied when establishing the connection
    // For now, just validate the settings
    if (!settings) {
        return;
    }
    // Settings validation would go here
}

void QoreHttpClientObject::setHttp2StreamPriority(int32_t stream_id, int32_t weight, int32_t dependency,
        bool exclusive, ExceptionSink* xsink) {
    SafeLocker sl(priv->m);
    if (!http_priv->http2_active || !http_priv->getH2Session()) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 is not active");
        return;
    }
    http_priv->getH2Session()->submitPriority(stream_id, dependency, weight, exclusive, xsink);
}

QoreStringNode* QoreHttpClientObject::getHttpVersion() const {
    // the protocol of the response of a sendUrl() request that was the last request (qore#7720)
    switch (http_priv->last_url_protocol.load()) {
        case 3:
            return new QoreStringNode("HTTP/3");
        case 2:
            return new QoreStringNode("HTTP/2");
        case 1: {
            AutoLocker al(priv->m);
            return new QoreStringNode(http_priv->http11 ? "HTTP/1.1" : "HTTP/1.0");
        }
        default:
            break;
    }
    if (http_priv->http3_active) {
        return new QoreStringNode("HTTP/3");
    }
    if (http_priv->http2_active) {
        return new QoreStringNode("HTTP/2");
    }
    AutoLocker al(priv->m);
    return new QoreStringNode(http_priv->http11 ? "HTTP/1.1" : "HTTP/1.0");
}

// copies the request headers of an extended CONNECT request into the header hash that is sent, as the other request
// paths do with qore_httpclient_priv::addAppendHeader(): a value that is not a string is sent as a string, the
// elements of a list as repeated headers, and an empty value is not sent; these headers were copied only if they were
// a string or a list, so that an int header was silently dropped; a pseudo-header field is not copied, as the client
// sets the pseudo-header fields of the request itself (the ":protocol" from the protocol argument): the Qore methods
// refuse one with HTTP-CLIENT-HEADER-ERROR before this (qore#9195), and one given by a caller of the C++ API is not sent
static int qore_copy_connect_request_headers(const QoreHashNode& headers, QoreHashNode& out, ExceptionSink* xsink) {
    strcase_set_t hdrs;
    ConstHashIterator hi(&headers);
    while (hi.next()) {
        if (hi.getKey()[0] == ':') {
            continue;
        }
        qore_httpclient_priv::addAppendHeader(hdrs, out, hi.getKey(), hi.get(), xsink);
        if (*xsink) {
            return -1;
        }
    }
    return 0;
}

QoreHashNode* QoreHttpClientObject::sendHttp2Connect(const char* path, const QoreHashNode* headers,
        const char* protocol, QoreHashNode* info, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "sendHttp2Connect", xsink);
    if (*xsink) {
        return nullptr;
    }

    ClientUrlSnapshot client_snapshot = http_priv->snapshotClientUrl();
    con_info this_connection = client_snapshot.conn;
    int timeout_ms = client_snapshot.timeout;

    if (this_connection.is_unix) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 extended CONNECT is not supported over UNIX sockets");
        return nullptr;
    }

    QoreString pathstr(client_snapshot.enc ? client_snapshot.enc : QCS_UTF8);
    bool path_already_encoded = false;
    const char* msgpath = http_priv->getMsgPath(xsink, this_connection, path, pathstr, path_already_encoded,
        &client_snapshot.default_path, client_snapshot.pre_encoded_urls);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h2_headers(new QoreHashNode(autoTypeInfo), xsink);
    h2_headers->setKeyValue(":protocol", new QoreStringNode(protocol), xsink);
    h2_headers->setKeyValue("host", http_priv->getHostHeaderValueUnlocked(this_connection), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (headers && qore_copy_connect_request_headers(*headers, **h2_headers, xsink)) {
        return nullptr;
    }

    std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder;
    HttpClientConnectionBase* conn = nullptr;
    {
        int conn_to = client_snapshot.connect_timeout_ms > 0 ? client_snapshot.connect_timeout_ms : timeout_ms;
        int64 conn_deadline_us = conn_to > 0 ? q_get_monotonic_us() + (int64)conn_to * 1000 : 0;
        bool retried_same_gen = false;
        bool force_own_mgr = false;
        while (true) {
            uint64_t disconnect_gen = qore_httpclient_priv::NoDisconnectGen;
            bool mgr_is_own = false;
            mgr_holder = http_priv->getConnMgr(client_snapshot, xsink, false, &disconnect_gen, force_own_mgr,
                &mgr_is_own);
            if (*xsink || !mgr_holder) {
                return nullptr;
            }
            // a persistent client opens the stream on its connection (qore#9677)
            conn = http_priv->acquireRequestConnection(*mgr_holder, client_snapshot.pin.get(),
                this_connection, true, xsink);
            if (!conn || *xsink) {
                if (http_priv->shouldRetryOnRetiredMgr(xsink, client_snapshot.pin.get(), mgr_holder, mgr_is_own,
                        disconnect_gen, conn_deadline_us, retried_same_gen, force_own_mgr)) {
                    continue;
                }
                return nullptr;
            }
            break;
        }
    }
    HttpClientConnectionManagerBase& mgr = *mgr_holder;

    ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
    // the stream and streaming-send reservation of the acquire is released once, by this code (qore#7309)
    HttpStreamReservation reservation(conn, true);
    auto close_and_evict_conn = [&]() {
        ExceptionSink close_xsink;
        mgr.closeAndEvict(conn, &close_xsink);
        close_xsink.clear();
    };
    conn->waitForReadyOrError(timeout_ms, xsink);
    if (*xsink || conn->isClosed()) {
        if (!*xsink) {
            xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR",
                "connection closed before HTTP/2 CONNECT request");
        }
        qore_httpclient_priv::replacePinnedUnsentError(client_snapshot.pin.get(), xsink);
        close_and_evict_conn();
        return nullptr;
    }

    if (conn->getProtocol() != HttpClientProtocol::H2) {
        reservation.release();
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 connection required for extended CONNECT");
        return nullptr;
    }

    QoreChannel* channel_raw = nullptr;
    auto close_channel_raw = [&]() {
        if (channel_raw) {
            ExceptionSink close_xsink;
            channel_raw->close();
            channel_raw->deref(&close_xsink);
            close_xsink.clear();
            channel_raw = nullptr;
        }
    };
    auto end_streaming_send = [&]() {
        ExceptionSink end_xsink;
        conn->pushSendData(nullptr, 0, &end_xsink);
        end_xsink.clear();
        conn->finishStreamingSend();
    };
    auto cleanup_failed_connect = [&]() {
        end_streaming_send();
        close_channel_raw();
    };
    // the submit takes the streaming-send slot of the reservation whatever its result; the stream slot is released
    // after it
    HttpClientEventSink* event_sink = http_priv->getEventSink();
    int64_t connect_recv_start_us = event_sink ? q_get_monotonic_us() : 0;
    reservation.streamingSendSubmitted();
    ReferenceHolder<QoreHashNode> submit_result(
        conn->submitRequestStreamingSend("CONNECT", msgpath, *h2_headers, true, channel_raw, xsink, event_sink),
        xsink);
    reservation.release();
    qore_httpclient_priv::replacePinnedUnsentError(client_snapshot.pin.get(), xsink);
    if (*xsink || !submit_result || !channel_raw) {
        close_channel_raw();
        return nullptr;
    }

    int64_t submitted_stream_id = submit_result->getKeyValue("stream_id").getAsBigInt();
    if (submitted_stream_id <= 0 || submitted_stream_id > INT32_MAX) {
        cleanup_failed_connect();
        xsink->raiseException("HTTP2-CONNECT-ERROR", "invalid HTTP/2 CONNECT stream id " QLLD,
            (int64)submitted_stream_id);
        return nullptr;
    }
    int32_t stream_id = static_cast<int32_t>(submitted_stream_id);

    while (true) {
        bool timed_out = false;
        bool has_value = false;
        ValueHolder rv(channel_raw->recv(timeout_ms, xsink, timed_out, has_value), xsink);
        if (*xsink) {
            cleanup_failed_connect();
            return nullptr;
        }
        if (timed_out) {
            if (event_sink) {
                event_sink->recordTimeoutWarning(q_get_monotonic_us(), connect_recv_start_us,
                    channel_raw->getPhaseState());
            }
            cleanup_failed_connect();
            mgr.abandonRequest(conn, stream_id);
            xsink->raiseException("HTTP2-CONNECT-ERROR",
                "timeout waiting for HTTP/2 CONNECT response (timeout: %d ms)", timeout_ms);
            return nullptr;
        }
        if (!has_value) {
            cleanup_failed_connect();
            xsink->raiseException("HTTP2-CONNECT-ERROR",
                "HTTP/2 connection closed before CONNECT response was received");
            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
            return nullptr;
        }
        if (rv->getType() != NT_HASH) {
            continue;
        }

        QoreHashNode* h = rv->get<QoreHashNode>();
        QoreValue err_val = h->getKeyValue("err");
        if (err_val.getType() == NT_STRING) {
            // note: these values can be held in inline short string storage, which has no
            // QoreStringNode; the helpers must stay in scope while the char pointers are used
            QoreStringDataHelper err_data(err_val);
            QoreStringDataHelper desc_data(h->getKeyValue("desc"));
            const char* err_str = err_data.c_str();
            const char* desc_str = desc_data ? desc_data.c_str() : "HTTP/2 CONNECT request failed";
            cleanup_failed_connect();
            xsink->raiseExceptionArg(err_str, h->getKeyValue("arg").refSelf(), "%s", desc_str);
            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
            return nullptr;
        }

        QoreValue sc_val = h->getKeyValue("status_code");
        if (sc_val.isNullOrNothing()) {
            continue;
        }

        int status_code = (int)sc_val.getAsBigInt();
        ReferenceHolder<QoreHashNode> out(new QoreHashNode(autoTypeInfo), xsink);
        out->setKeyValue("status_code", status_code, xsink);
        out->setKeyValue("stream_id", stream_id, xsink);
        QoreValue hdr_val = h->getKeyValue("headers");
        if (hdr_val.getType() == NT_HASH) {
            out->setKeyValue("headers", hdr_val.refSelf(), xsink);
        }
        if (*xsink) {
            cleanup_failed_connect();
            return nullptr;
        }

        if (info) {
            info->setKeyValue("http2", true, xsink);
            info->setKeyValue("stream_id", stream_id, xsink);
            info->setKeyValue("status_code", status_code, xsink);
            if (hdr_val.getType() == NT_HASH) {
                info->setKeyValue("response-headers", hdr_val.refSelf(), xsink);
            }
            if (*xsink) {
                cleanup_failed_connect();
                return nullptr;
            }
        }

        if (status_code != 200) {
            cleanup_failed_connect();
            xsink->raiseException("HTTP2-CONNECT-ERROR",
                "HTTP/2 CONNECT request failed with status %d", status_code);
            return nullptr;
        }

        // the tunnel data that came with the response header is given by the first read (qore#9718)
        ResponseEventRest event_rest;
        event_rest.set(*h);

        {
            SafeLocker sl(priv->m);
            http_priv->clearH2ConnectStream();
            http_priv->clearH3ConnectStream();
            conn->ref();
            http_priv->h2_connect_conn = conn;
            http_priv->h2_connect_channel = channel_raw;
            http_priv->h2_connect_stream_id = stream_id;
            http_priv->h2_connect_stream_closed = false;
            http_priv->h2_connect_pending = event_rest.refBody();
            http_priv->http2_active = true;
            http_priv->last_url_protocol = 0;
            http_priv->setActiveH2StreamId(stream_id);
        }
        return out.release();
    }
}

QoreHashNode* QoreHttpClientObject::sendHttp3Connect(const char* path, const QoreHashNode* headers,
        const char* protocol, QoreHashNode* info, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "sendHttp3Connect", xsink);
    if (*xsink) {
        return nullptr;
    }

    ClientUrlSnapshot client_snapshot = http_priv->snapshotClientUrl();
#ifdef DEBUG
    // a test makes the copy older than the client's settings here with dbg_http_client_set_url_after_snapshot()
    // (qore#9509)
    http_priv->debugSetUrlAfterSnapshot();
#endif
    con_info this_connection = client_snapshot.conn;
    int timeout_ms = client_snapshot.timeout;

    if (this_connection.is_unix) {
        xsink->raiseException("HTTP3-ERROR", "HTTP/3 extended CONNECT is not supported over UNIX sockets");
        return nullptr;
    }
    if (!this_connection.ssl) {
        xsink->raiseException("HTTP3-ERROR", "HTTP/3 extended CONNECT requires an HTTPS URL");
        return nullptr;
    }

    QoreString pathstr(client_snapshot.enc ? client_snapshot.enc : QCS_UTF8);
    bool path_already_encoded = false;
    const char* msgpath = http_priv->getMsgPath(xsink, this_connection, path, pathstr, path_already_encoded,
        &client_snapshot.default_path, client_snapshot.pre_encoded_urls);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> h3_headers(new QoreHashNode(autoTypeInfo), xsink);
    h3_headers->setKeyValue(":protocol", new QoreStringNode(protocol), xsink);
    h3_headers->setKeyValue("host", http_priv->getHostHeaderValueUnlocked(this_connection), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (headers && qore_copy_connect_request_headers(*headers, **h3_headers, xsink)) {
        return nullptr;
    }

    // a change of the client to HTTP/3 would leave the connection that a persistent client is bound to (qore#9677)
    if (client_snapshot.pin && client_snapshot.pin->get()->getProtocol() != HttpClientProtocol::H3) {
        if (client_snapshot.pin->isDead()) {
            qore_http_manager_ops::raisePinnedClosed(xsink);
        } else {
            qore_httpclient_priv::raisePinnedOther(xsink, "an HTTP/3 CONNECT request");
        }
        return nullptr;
    }

    bool forced_h3 = !client_snapshot.pin && !http_priv->http3_active.load(std::memory_order_acquire);
    std::shared_ptr<HttpClientConnectionManagerBase> existing_mgr = http_priv->getConnMgrIfPresent();
    // the manager is replaced by an HTTP/3 one as one decision, and the old one is retired, so that the requests of
    // other threads in progress on it complete; when another thread's request changes the manager meanwhile, the
    // change is made for the manager that it made (qore#7741)
    // the number of the upgrade made by this request, if any (qore#9509)
    uint64_t upgrade_epoch = 0;
    bool upgraded = false;
    for (int i = 0; i < 2 && !client_snapshot.pin && (forced_h3 || (existing_mgr
            && existing_mgr->getOptions().protocol != HttpClientProtocol::H3)); ++i) {
        if (http_priv->replaceConnMgrIf(existing_mgr, true, client_snapshot.settings_gen, &upgrade_epoch)) {
            upgraded = true;
            break;
        }
        existing_mgr = http_priv->getConnMgrIfPresent();
    }

    // a forced change that this request made is undone when the CONNECT fails before it is sent; one refused (to a
    // copy of the settings older than the client's, or as another request changed the manager first) changed
    // nothing, and the client's manager, or another request's, is left as it is (qore#9509)
    auto restore_forced_h3 = [&]() {
        if (forced_h3 && upgraded) {
            http_priv->fallbackFromUpgrade(upgrade_epoch);
        }
    };

    std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder;
    HttpClientConnectionBase* conn = nullptr;
    {
        int conn_to = client_snapshot.connect_timeout_ms > 0 ? client_snapshot.connect_timeout_ms : timeout_ms;
        int64 conn_deadline_us = conn_to > 0 ? q_get_monotonic_us() + (int64)conn_to * 1000 : 0;
        bool retried_same_gen = false;
        bool force_own_mgr = false;
        while (true) {
            uint64_t disconnect_gen = qore_httpclient_priv::NoDisconnectGen;
            bool mgr_is_own = false;
            mgr_holder = http_priv->getConnMgr(client_snapshot, xsink, false, &disconnect_gen, force_own_mgr,
                &mgr_is_own);
            if (*xsink || !mgr_holder) {
                restore_forced_h3();
                return nullptr;
            }
            // a persistent client opens the stream on its connection (qore#9677)
            conn = http_priv->acquireRequestConnection(*mgr_holder, client_snapshot.pin.get(),
                this_connection, true, xsink);
            if (!conn || *xsink) {
                if (http_priv->shouldRetryOnRetiredMgr(xsink, client_snapshot.pin.get(), mgr_holder, mgr_is_own,
                        disconnect_gen, conn_deadline_us, retried_same_gen, force_own_mgr)) {
                    continue;
                }
                restore_forced_h3();
                return nullptr;
            }
            break;
        }
    }
    HttpClientConnectionManagerBase& mgr = *mgr_holder;

    ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
    // the stream and streaming-send reservation of the acquire is released once, by this code (qore#7309)
    HttpStreamReservation reservation(conn, true);
    auto close_and_evict_conn = [&]() {
        ExceptionSink close_xsink;
        mgr.closeAndEvict(conn, &close_xsink);
        close_xsink.clear();
    };
    conn->waitForReadyOrError(timeout_ms, xsink);
    if (*xsink || conn->isClosed()) {
        if (!*xsink) {
            xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR",
                "connection closed before HTTP/3 CONNECT request");
        }
        qore_httpclient_priv::replacePinnedUnsentError(client_snapshot.pin.get(), xsink);
        close_and_evict_conn();
        restore_forced_h3();
        return nullptr;
    }

    if (conn->getProtocol() != HttpClientProtocol::H3) {
        reservation.release();
        restore_forced_h3();
        xsink->raiseException("HTTP3-ERROR", "HTTP/3 connection required for extended CONNECT");
        return nullptr;
    }

    QoreChannel* channel_raw = nullptr;
    auto close_channel_raw = [&]() {
        if (channel_raw) {
            ExceptionSink close_xsink;
            channel_raw->close();
            channel_raw->deref(&close_xsink);
            close_xsink.clear();
            channel_raw = nullptr;
        }
    };
    auto end_streaming_send = [&]() {
        ExceptionSink end_xsink;
        conn->pushSendData(nullptr, 0, &end_xsink);
        end_xsink.clear();
        conn->finishStreamingSend();
    };
    auto cleanup_failed_connect = [&]() {
        end_streaming_send();
        close_channel_raw();
    };
    // the submit takes the streaming-send slot of the reservation whatever its result; the stream slot is released
    // after it
    HttpClientEventSink* event_sink = http_priv->getEventSink();
    int64_t connect_recv_start_us = event_sink ? q_get_monotonic_us() : 0;
    reservation.streamingSendSubmitted();
    ReferenceHolder<QoreHashNode> submit_result(
        conn->submitRequestStreamingSend("CONNECT", msgpath, *h3_headers, true, channel_raw, xsink, event_sink),
        xsink);
    reservation.release();
    qore_httpclient_priv::replacePinnedUnsentError(client_snapshot.pin.get(), xsink);
    if (*xsink || !submit_result || !channel_raw) {
        close_channel_raw();
        restore_forced_h3();
        return nullptr;
    }

    int64_t stream_id = submit_result->getKeyValue("stream_id").getAsBigInt();
    if (stream_id < 0) {
        cleanup_failed_connect();
        restore_forced_h3();
        xsink->raiseException("HTTP3-CONNECT-ERROR", "invalid HTTP/3 CONNECT stream id " QLLD,
            (int64)stream_id);
        return nullptr;
    }

    while (true) {
        bool timed_out = false;
        bool has_value = false;
        ValueHolder rv(channel_raw->recv(timeout_ms, xsink, timed_out, has_value), xsink);
        if (*xsink) {
            cleanup_failed_connect();
            restore_forced_h3();
            return nullptr;
        }
        if (timed_out) {
            if (event_sink) {
                event_sink->recordTimeoutWarning(q_get_monotonic_us(), connect_recv_start_us,
                    channel_raw->getPhaseState());
            }
            cleanup_failed_connect();
            mgr.abandonRequest(conn, stream_id);
            restore_forced_h3();
            xsink->raiseException("HTTP3-CONNECT-ERROR",
                "timeout waiting for HTTP/3 CONNECT response (timeout: %d ms)", timeout_ms);
            return nullptr;
        }
        if (!has_value) {
            cleanup_failed_connect();
            restore_forced_h3();
            xsink->raiseException("HTTP3-CONNECT-ERROR",
                "HTTP/3 connection closed before CONNECT response was received");
            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
            return nullptr;
        }
        if (rv->getType() != NT_HASH) {
            continue;
        }

        QoreHashNode* h = rv->get<QoreHashNode>();
        QoreValue err_val = h->getKeyValue("err");
        if (err_val.getType() == NT_STRING) {
            // note: these values can be held in inline short string storage, which has no
            // QoreStringNode; the helpers must stay in scope while the char pointers are used
            QoreStringDataHelper err_data(err_val);
            QoreStringDataHelper desc_data(h->getKeyValue("desc"));
            const char* err_str = err_data.c_str();
            const char* desc_str = desc_data ? desc_data.c_str() : "HTTP/3 CONNECT request failed";
            cleanup_failed_connect();
            restore_forced_h3();
            xsink->raiseExceptionArg(err_str, h->getKeyValue("arg").refSelf(), "%s", desc_str);
            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
            return nullptr;
        }

        QoreValue sc_val = h->getKeyValue("status_code");
        if (sc_val.isNullOrNothing()) {
            continue;
        }

        int status_code = (int)sc_val.getAsBigInt();
        ReferenceHolder<QoreHashNode> out(new QoreHashNode(autoTypeInfo), xsink);
        out->setKeyValue("status_code", status_code, xsink);
        out->setKeyValue("stream_id", QoreValue((int64)stream_id), xsink);
        out->setKeyValue("http_version", new QoreStringNode("3"), xsink);
        QoreValue hdr_val = h->getKeyValue("headers");
        if (hdr_val.getType() == NT_HASH) {
            out->setKeyValue("headers", hdr_val.refSelf(), xsink);
        }
        if (*xsink) {
            cleanup_failed_connect();
            restore_forced_h3();
            return nullptr;
        }

        if (info) {
            info->setKeyValue("http3", true, xsink);
            info->setKeyValue("stream_id", QoreValue((int64)stream_id), xsink);
            info->setKeyValue("status_code", status_code, xsink);
            if (hdr_val.getType() == NT_HASH) {
                info->setKeyValue("response-headers", hdr_val.refSelf(), xsink);
            }
            if (*xsink) {
                cleanup_failed_connect();
                restore_forced_h3();
                return nullptr;
            }
        }

        if (status_code != 200) {
            cleanup_failed_connect();
            restore_forced_h3();
            xsink->raiseException("HTTP3-CONNECT-ERROR",
                "HTTP/3 CONNECT request failed with status %d", status_code);
            return nullptr;
        }

        // the tunnel data that came with the response header is given by the first read (qore#9718)
        ResponseEventRest event_rest;
        event_rest.set(*h);

        {
            SafeLocker sl(priv->m);
            http_priv->clearH2ConnectStream();
            http_priv->clearH3ConnectStream();
            conn->ref();
            http_priv->h3_connect_conn = conn;
            http_priv->h3_connect_channel = channel_raw;
            http_priv->h3_connect_stream_id = stream_id;
            http_priv->h3_connect_stream_closed = false;
            http_priv->h3_connect_pending = event_rest.refBody();
            // the client's protocol state changes only while the request's manager is still the client's: a request
            // whose copy of the client's settings became older, or whose manager another thread replaced or
            // disconnect() or setProxyURL() detached meanwhile, does not put the client back on HTTP/3 (qore#9509)
            {
                std::lock_guard<std::mutex> lk(http_priv->conn_mgr_lock);
                if (http_priv->conn_mgr == mgr_holder) {
                    http_priv->http3_active = true;
                    http_priv->http2_active = false;
                }
            }
            http_priv->last_url_protocol = 0;
        }
        return out.release();
    }
}

int QoreHttpClientObject::sendHttp2StreamData(int32_t stream_id, const BinaryNode* data,
        bool end_stream, int timeout_ms, ExceptionSink* xsink) {
    HttpClientConnectionBase* conn = nullptr;
    {
        SafeLocker sl(priv->m);
        if (http_priv->h2_connect_conn) {
            if (stream_id != http_priv->h2_connect_stream_id) {
                xsink->raiseException("HTTP2-ERROR",
                    "HTTP/2 stream id %d is not active on this HTTPClient", stream_id);
                return -1;
            }
            conn = http_priv->h2_connect_conn;
            conn->ref();
        }
    }
    if (conn) {
        ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
        const void* ptr = data ? data->getPtr() : nullptr;
        size_t len = data ? data->size() : 0;
        if (len) {
            conn->pushSendData(ptr, len, xsink);
        }
        if (!*xsink && end_stream) {
            conn->pushSendData(nullptr, 0, xsink);
        }
        return *xsink ? -1 : 0;
    }

    xsink->raiseException("HTTP2-ERROR", "no active HTTP/2 CONNECT stream on this HTTPClient");
    return -1;
}

BinaryNode* QoreHttpClientObject::readHttp2StreamData(int32_t stream_id, int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readHttp2StreamData", xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreChannel* ch = nullptr;
    {
        SafeLocker sl(priv->m);
        if (http_priv->h2_connect_channel) {
            if (stream_id != http_priv->h2_connect_stream_id) {
                xsink->raiseException("HTTP2-ERROR",
                    "HTTP/2 stream id %d is not active on this HTTPClient", stream_id);
                return nullptr;
            }
            if (http_priv->h2_connect_pending) {
                BinaryNode* pending = http_priv->h2_connect_pending;
                http_priv->h2_connect_pending = nullptr;
                return pending;
            }
            if (http_priv->h2_connect_stream_closed) {
                return nullptr;
            }
            ch = http_priv->h2_connect_channel;
            ch->ref();
        }
    }
    if (ch) {
        ReferenceHolder<QoreChannel> channel(ch, xsink);
        while (true) {
            bool timed_out = false;
            bool has_value = false;
            ValueHolder rv(channel->recv(timeout_ms, xsink, timed_out, has_value), xsink);
            if (*xsink) {
                return nullptr;
            }
            if (timed_out) {
                return nullptr;
            }
            if (!has_value) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h2_connect_stream_id) {
                    http_priv->h2_connect_stream_closed = true;
                }
                return nullptr;
            }
            if (rv->getType() != NT_HASH) {
                continue;
            }

            QoreHashNode* h = rv->get<QoreHashNode>();
            QoreValue err_val = h->getKeyValue("err");
            if (err_val.getType() == NT_STRING) {
                // note: these values can be held in inline short string storage, which has no
                // QoreStringNode; the helpers must stay in scope while the char pointers are used
                QoreStringDataHelper err_data(err_val);
                QoreStringDataHelper desc_data(h->getKeyValue("desc"));
                const char* err_str = err_data.c_str();
                const char* desc_str = desc_data ? desc_data.c_str() : "HTTP/2 stream read failed";
                xsink->raiseExceptionArg(err_str, h->getKeyValue("arg").refSelf(), "%s", desc_str);
                qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                return nullptr;
            }
            QoreValue legacy_error = h->getKeyValue("error");
            if (legacy_error.getAsBool()) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h2_connect_stream_id) {
                    http_priv->h2_connect_stream_closed = true;
                }
                return nullptr;
            }

            bool end_stream = h->getKeyValue("end_stream").getAsBool();
            QoreValue body_val = h->getKeyValue("body");
            if (!body_val.isNullOrNothing()) {
                if (end_stream) {
                    SafeLocker sl(priv->m);
                    if (stream_id == http_priv->h2_connect_stream_id) {
                        http_priv->h2_connect_stream_closed = true;
                    }
                }
                if (body_val.getType() == NT_BINARY) {
                    return static_cast<BinaryNode*>(body_val.get<const BinaryNode>()->refSelf());
                }
                if (body_val.getType() == NT_STRING) {
                    // note: the body can be held in inline short string storage, which has no
                    // QoreStringNode, so the data helper must be used to read the bytes
                    QoreStringDataHelper str(body_val);
                    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
                    bin->append(str.c_str(), str.size());
                    return bin.release();
                }
            }
            if (end_stream) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h2_connect_stream_id) {
                    http_priv->h2_connect_stream_closed = true;
                }
                return nullptr;
            }
        }
    }

    xsink->raiseException("HTTP2-ERROR", "no active HTTP/2 CONNECT stream on this HTTPClient");
    return nullptr;
}

int32_t QoreHttpClientObject::getHttp2StreamId() const {
    AutoLocker al(priv->m);
    if (http_priv->h2_connect_stream_id) {
        return http_priv->h2_connect_stream_id;
    }
    return http_priv->h2_stream_id;
}

bool QoreHttpClientObject::hasHttp2StreamData(int32_t stream_id) const {
    SafeLocker sl(priv->m);
    if (http_priv->h2_connect_channel && stream_id == http_priv->h2_connect_stream_id) {
        return http_priv->h2_connect_pending || !http_priv->h2_connect_channel->empty();
    }
    if (!http_priv->http2_active || !http_priv->getH2Session()) {
        return false;
    }
    Http2StreamInfo* stream = http_priv->getH2Session()->getStream(stream_id);
    return stream && !stream->body.empty();
}

bool QoreHttpClientObject::isHttp2StreamClosed(int32_t stream_id) const {
    SafeLocker sl(priv->m);
    if (http_priv->h2_connect_channel && stream_id == http_priv->h2_connect_stream_id) {
        return http_priv->h2_connect_stream_closed;
    }
    if (!http_priv->http2_active || !http_priv->getH2Session()) {
        return true;
    }
    return http_priv->getH2Session()->isStreamClosed(stream_id);
}

bool QoreHttpClientObject::isHttp3StreamClosed(int64_t stream_id) const {
    SafeLocker sl(priv->m);
    if (http_priv->h3_connect_channel && stream_id == http_priv->h3_connect_stream_id) {
        return http_priv->h3_connect_stream_closed;
    }
    return true;
}

bool QoreHttpClientObject::isHttp2DataAvailable(int32_t stream_id, int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "isHttp2DataAvailable", xsink);
    if (*xsink) {
        return false;
    }

    QoreChannel* ch = nullptr;
    bool h2_active = false;
    {
        SafeLocker sl(priv->m);
        if (http_priv->h2_connect_channel && stream_id == http_priv->h2_connect_stream_id) {
            if (http_priv->h2_connect_pending) {
                return true;
            }
            if (http_priv->h2_connect_stream_closed) {
                return false;
            }
            ch = http_priv->h2_connect_channel;
            ch->ref();
        }
        h2_active = http_priv->http2_active && http_priv->getH2Session();
    }
    if (ch) {
        ReferenceHolder<QoreChannel> channel(ch, xsink);
        return channel->waitReadable(timeout_ms, xsink);
    }

    // Fall back to the Socket method if not in HTTP/2 mode; it executes
    // readiness through the async I/O controller. This preserves the
    // historical HTTP/1 WebSocket-upgrade behavior of this method.
    if (!h2_active) {
        return QoreSocketObject::isDataAvailable(xsink, timeout_ms);
    }

    xsink->raiseException("HTTP2-ERROR", "no active HTTP/2 CONNECT stream on this HTTPClient");
    return false;
}

int QoreHttpClientObject::sendHttp3StreamData(int64_t stream_id, const BinaryNode* data,
        bool end_stream, int timeout_ms, ExceptionSink* xsink) {
    HttpClientConnectionBase* conn = nullptr;
    {
        SafeLocker sl(priv->m);
        if (http_priv->h3_connect_conn) {
            if (stream_id != http_priv->h3_connect_stream_id) {
                xsink->raiseException("HTTP3-ERROR",
                    "HTTP/3 stream id " QLLD " is not active on this HTTPClient",
                    (int64)stream_id);
                return -1;
            }
            conn = http_priv->h3_connect_conn;
            conn->ref();
        }
    }
    if (conn) {
        ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
        const void* ptr = data ? data->getPtr() : nullptr;
        size_t len = data ? data->size() : 0;
        if (len) {
            conn->pushSendData(ptr, len, xsink);
        }
        if (!*xsink && end_stream) {
            conn->pushSendData(nullptr, 0, xsink);
        }
        return *xsink ? -1 : 0;
    }

    xsink->raiseException("HTTP3-ERROR", "no active HTTP/3 CONNECT stream on this HTTPClient");
    return -1;
}

BinaryNode* QoreHttpClientObject::readHttp3StreamData(int64_t stream_id, int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readHttp3StreamData", xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreChannel* ch = nullptr;
    {
        SafeLocker sl(priv->m);
        if (http_priv->h3_connect_channel) {
            if (stream_id != http_priv->h3_connect_stream_id) {
                xsink->raiseException("HTTP3-ERROR",
                    "HTTP/3 stream id " QLLD " is not active on this HTTPClient",
                    (int64)stream_id);
                return nullptr;
            }
            if (http_priv->h3_connect_pending) {
                BinaryNode* pending = http_priv->h3_connect_pending;
                http_priv->h3_connect_pending = nullptr;
                return pending;
            }
            if (http_priv->h3_connect_stream_closed) {
                return nullptr;
            }
            ch = http_priv->h3_connect_channel;
            ch->ref();
        }
    }
    if (ch) {
        ReferenceHolder<QoreChannel> channel(ch, xsink);
        while (true) {
            bool timed_out = false;
            bool has_value = false;
            ValueHolder rv(channel->recv(timeout_ms, xsink, timed_out, has_value), xsink);
            if (*xsink) {
                return nullptr;
            }
            if (timed_out) {
                return nullptr;
            }
            if (!has_value) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h3_connect_stream_id) {
                    http_priv->h3_connect_stream_closed = true;
                }
                return nullptr;
            }
            if (rv->getType() != NT_HASH) {
                continue;
            }

            QoreHashNode* h = rv->get<QoreHashNode>();
            QoreValue err_val = h->getKeyValue("err");
            if (err_val.getType() == NT_STRING) {
                // note: these values can be held in inline short string storage, which has no
                // QoreStringNode; the helpers must stay in scope while the char pointers are used
                QoreStringDataHelper err_data(err_val);
                QoreStringDataHelper desc_data(h->getKeyValue("desc"));
                const char* err_str = err_data.c_str();
                const char* desc_str = desc_data ? desc_data.c_str() : "HTTP/3 stream read failed";
                xsink->raiseExceptionArg(err_str, h->getKeyValue("arg").refSelf(), "%s", desc_str);
                qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                return nullptr;
            }
            QoreValue legacy_error = h->getKeyValue("error");
            if (legacy_error.getAsBool()) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h3_connect_stream_id) {
                    http_priv->h3_connect_stream_closed = true;
                }
                return nullptr;
            }

            bool end_stream = h->getKeyValue("end_stream").getAsBool();
            QoreValue body_val = h->getKeyValue("body");
            if (!body_val.isNullOrNothing()) {
                if (end_stream) {
                    SafeLocker sl(priv->m);
                    if (stream_id == http_priv->h3_connect_stream_id) {
                        http_priv->h3_connect_stream_closed = true;
                    }
                }
                if (body_val.getType() == NT_BINARY) {
                    return static_cast<BinaryNode*>(body_val.get<const BinaryNode>()->refSelf());
                }
                if (body_val.getType() == NT_STRING) {
                    // note: the body can be held in inline short string storage, which has no
                    // QoreStringNode, so the data helper must be used to read the bytes
                    QoreStringDataHelper str(body_val);
                    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
                    bin->append(str.c_str(), str.size());
                    return bin.release();
                }
            }
            if (end_stream) {
                SafeLocker sl(priv->m);
                if (stream_id == http_priv->h3_connect_stream_id) {
                    http_priv->h3_connect_stream_closed = true;
                }
                return nullptr;
            }
        }
    }

    xsink->raiseException("HTTP3-ERROR", "no active HTTP/3 CONNECT stream on this HTTPClient");
    return nullptr;
}

int QoreHttpClientObject::setProxyURL(const char* proxy, ExceptionSink* xsink)  {
    qore_socket_private* close_priv = nullptr;
    std::shared_ptr<HttpClientConnectionManagerBase> old_mgr;
    // the managers derived from the client's (qore#9201, qore#9281)
    HttpDerivedConnMgrs old_xo_mgr;
    int rc;

    {
        SafeLocker sl(priv->m);

        if (priv->checkNonBlock(xsink)) {
            return -1;
        }

        close_priv = http_priv->disconnect_unlocked_prepare_close();
        // the client's connections are closed: a persistent client stays persistent and sends no request until it is
        // not persistent any more (qore#9677)
        http_priv->killPinUnlocked();
        if (!proxy || !proxy[0]) {
            http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
            http_priv->proxy_connection.clear();
            rc = 0;
        } else {
            rc = http_priv->setProxyUrlUnlocked(proxy, xsink);
        }
        old_mgr = http_priv->resetConnMgr(old_xo_mgr);
    }
    qore_httpclient_priv::closeDetachedConnMgr(old_mgr);
    qore_httpclient_priv::closeDetachedXoConnMgr(old_xo_mgr);
    // the managers that the client retired are closed with it (qore#7741)
    http_priv->closeRetiredConnMgrs();
    qore_httpclient_priv::closeReferencedSocket(close_priv);
    return rc;
}

QoreStringNode* QoreHttpClientObject::getProxyURL()  {
    SafeLocker sl(priv->m);

    if (!http_priv->proxy_connection.has_url())
        return nullptr;

    return http_priv->proxy_connection.get_url();
}

QoreStringNode* QoreHttpClientObject::getProxyURL(int code)  {
    SafeLocker sl(priv->m);

    if (!http_priv->proxy_connection.has_url()) {
        return nullptr;
    }

    return http_priv->proxy_connection.get_url(code);
}

QoreStringNode* QoreHttpClientObject::getSafeProxyURL()  {
    SafeLocker sl(priv->m);

    if (!http_priv->proxy_connection.has_url()) {
        return nullptr;
    }

    return http_priv->proxy_connection.get_url(URL_MASK_PASSWORD);
}

void QoreHttpClientObject::clearProxyURL() {
    qore_socket_private* close_priv = nullptr;
    std::shared_ptr<HttpClientConnectionManagerBase> old_mgr;
    // the managers derived from the client's (qore#9201, qore#9281)
    HttpDerivedConnMgrs old_xo_mgr;
    {
        SafeLocker sl(priv->m);
        close_priv = http_priv->disconnect_unlocked_prepare_close();
        // see setProxyURL() (qore#9677)
        http_priv->killPinUnlocked();
        http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
        http_priv->proxy_connection.clear();
        old_mgr = http_priv->resetConnMgr(old_xo_mgr);
    }
    qore_httpclient_priv::closeDetachedConnMgr(old_mgr);
    qore_httpclient_priv::closeDetachedXoConnMgr(old_xo_mgr);
    // the managers that the client retired are closed with it (qore#7741)
    http_priv->closeRetiredConnMgrs();
    qore_httpclient_priv::closeReferencedSocket(close_priv);
}

QoreStringNode* QoreHttpClientObject::getUsername() const {
    SafeLocker sl(priv->m);
    if (!http_priv->connection.username.empty()) {
        return new QoreStringNode(http_priv->connection.username);
    }
    return nullptr;
}

QoreStringNode* QoreHttpClientObject::getPassword() const {
    SafeLocker sl(priv->m);
    if (!http_priv->connection.password.empty()) {
        return new QoreStringNode(http_priv->connection.password);
    }
    return nullptr;
}

QoreStringNode* QoreHttpClientObject::getProxyUsername() const {
    SafeLocker sl(priv->m);
    if (!http_priv->proxy_connection.username.empty()) {
        return new QoreStringNode(http_priv->proxy_connection.username);
    }
    return nullptr;
}

QoreStringNode* QoreHttpClientObject::getProxyPassword() const {
    SafeLocker sl(priv->m);
    if (!http_priv->proxy_connection.password.empty()) {
        return new QoreStringNode(http_priv->proxy_connection.password);
    }
    return nullptr;
}

void qore_httpclient_set_secure(QoreHttpClientObject& client, bool secure, ExceptionSink* xsink) {
    auto* http = qore_httpclient_priv::get(client);
    SafeLocker sl(http->msock->m);
    if (http->owned_origin && secure != http->connection.ssl) {
        con_info target(http->connection);
        target.ssl = secure;
        if (http->checkCredentialOrigin(target, secure ? "https" : "http", xsink)) {
            return;
        }
    }
    http->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
    if (secure != http->connection.ssl) {
        // the connection of a persistent client does not serve another origin (qore#9677)
        http->killPinUnlocked();
    }
    http->connection.ssl = secure;
}

//! The connection that the information methods of a client describe (qore#9702)
/** Keeps the connection and its socket for the call; a query runs without the client's lock, as it can wait for the
    I/O thread.  See qore_httpclient_get_peer_info() for the connection that is selected.
*/
class HttpClientInfoConnection {
public:
    //! Selects the connection; raises an exception if there is none
    DLLLOCAL HttpClientInfoConnection(QoreHttpClientObject& client, const char* mname, ExceptionSink* xsink)
            : xsink(xsink), mname(mname), http(qore_httpclient_priv::get(client)) {
        bool open;
        {
            AutoLocker al(http->msock->m);
            pin = http->pin;
            open = pin || http->msock->socket->isOpen();
            if (!pin && open) {
                client.ref();
                sock = &client;
                return;
            }
        }
        if (!open || pin->isDead()) {
            raiseGone();
            return;
        }
        HttpClientConnectionBase* conn = pin->get();
        tls = conn->isSslRequired();
        switch (conn->getProtocol()) {
            case HttpClientProtocol::H1:
                sock = static_cast<Http1ClientConnection*>(conn)->getReferencedSocket();
                // also a connection to an HTTPS proxy for an HTTP URL
                tls = static_cast<Http1ClientConnection*>(conn)->usesTls();
                break;
            case HttpClientProtocol::H2:
                sock = static_cast<Http2ClientConnection*>(conn)->getReferencedSocket();
                break;
            case HttpClientProtocol::H3: {
                Http3ClientConnection* h3 = static_cast<Http3ClientConnection*>(conn);
                sock = h3->getReferencedSocket();
                quic_session_id = h3->getQuicSessionId();
                if (quic_session_id <= 0) {
                    raiseGone();
                    return;
                }
                break;
            }
            // a setting of a manager, never the protocol of a connection
            case HttpClientProtocol::NEGOTIATE:
                assert(false);
                break;
        }
        if (!sock) {
            raiseGone();
            return;
        }
#ifdef DEBUG
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::ClientInfo, nullptr);
#endif
    }

    DLLLOCAL ~HttpClientInfoConnection() {
        if (sock) {
            sock->deref(xsink);
        }
    }

    HttpClientInfoConnection(const HttpClientInfoConnection&) = delete;
    HttpClientInfoConnection& operator=(const HttpClientInfoConnection&) = delete;

    //! Returns true if there is a connection to describe; otherwise an exception was raised
    DLLLOCAL explicit operator bool() const {
        return sock && !*xsink;
    }

    DLLLOCAL QoreSocketObject* operator->() const {
        return sock;
    }

    //! Returns the library-internal operations of the socket
    DLLLOCAL qore_socket_object_private priv() const {
        return qore_socket_object_private(sock);
    }

    //! Returns the QUIC session of an HTTP/3 connection, 0 for another one
    DLLLOCAL int64_t quicSession() const {
        return quic_session_id;
    }

    //! Returns true if the connection that the client is bound to uses TLS to the server or to the proxy
    DLLLOCAL bool usesTls() const {
        return tls;
    }

    //! Returns true if the connection is the one that the client is bound to
    DLLLOCAL bool isPinned() const {
        return static_cast<bool>(pin);
    }

    //! Checks the end of a query of the connection that the client is bound to
    /** A connection that ends during the call has no TLS state any more: this must not look like a connection without
        TLS or without a certificate.  A value that was read is not returned either if the connection is closed then,
        so the result does not depend on when its socket is closed after that.

        @param found true if the query gave a value
        @param required true if a TLS connection always has a value

        @return 0 if the result can be returned, -1 if an exception was raised
    */
    DLLLOCAL int check(bool found, bool required) {
        if (!pin) {
            if (!*xsink && !found && !isOwnSocketOpen()) {
                raiseGone();
            }
            return *xsink ? -1 : 0;
        }
#ifdef DEBUG
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::ClientInfoRead, nullptr);
#endif
        bool closed = isPinClosed();
        if (!closed) {
            if (*xsink) {
                // the socket can be closed, or have no peer after a reset, before the connection is marked as closed
                QoreStringDataHelper err(xsink->getExceptionErr());
                closed = err == "SOCKET-NOT-OPEN" || err == "QUIC-SESSION-ERROR" || err == "SOCKET-GETPEERINFO-ERROR"
                    || err == "SOCKET-GETSOCKETINFO-ERROR";
            } else {
                closed = !found && required && tls;
            }
        }
        if (closed) {
            xsink->clear();
            raiseGone();
        }
        return *xsink ? -1 : 0;
    }

private:
    ExceptionSink* xsink;
    //! the name of the method, for exceptions
    const char* mname;
    //! the client, which the caller holds
    qore_httpclient_priv* http;
    //! the pin of a persistent client, which keeps the connection
    std::shared_ptr<HttpConnectionPin> pin;
    //! the socket of the connection; a reference is held
    QoreSocketObject* sock = nullptr;
    int64_t quic_session_id = 0;
    //! true if the connection that the client is bound to uses TLS to the server or to the proxy
    bool tls = false;

    //! Returns true if the connection that the client is bound to is closed
    /** Its operation ends before the connection is marked as closed; there is no TLS state to read any more then
    */
    DLLLOCAL bool isPinClosed() const {
        return pin->isDead() || qore_http_manager_ops::isOperationClosed(*pin->get());
    }

    //! Returns true if the client's own socket is open; takes the client's lock
    DLLLOCAL bool isOwnSocketOpen() const {
        AutoLocker al(http->msock->m);
        return http->msock->socket->isOpen();
    }

    //! Raises the exception for a missing connection; the cancellation of the thread is reported as such
    /** Called without the client's lock, as the check of the cancellation can call other code
    */
    DLLLOCAL void raiseGone() const {
        if (qore_socket_raise_pending_cancel(mname, xsink)) {
            return;
        }
        if (pin) {
            qore_http_manager_ops::raisePinnedClosed(xsink);
            return;
        }
        xsink->raiseException("SOCKET-NOT-OPEN", "HTTPClient::%s() cannot describe a connection: the client's "
            "requests take a connection from its pool; call HTTPClient::setPersistent() to bind the client to its "
            "connection first", mname);
    }
};

//! Returns the open connection that a persistent client is bound to (qore#9702)
/** @param client the client
    @param pinned set to true if the client is persistent, also if its connection is closed

    @return the pin, which keeps the connection, or nullptr if the client is not persistent or the connection is closed
*/
static std::shared_ptr<HttpConnectionPin> qore_httpclient_get_open_pin(QoreHttpClientObject& client, bool& pinned) {
    qore_httpclient_priv* http = qore_httpclient_priv::get(client);
    std::shared_ptr<HttpConnectionPin> pin;
    {
        AutoLocker al(http->msock->m);
        pin = http->pin;
    }
    pinned = static_cast<bool>(pin);
    // the operation of a connection ends before the connection is marked as closed
    if (pin && (pin->isDead() || qore_http_manager_ops::isOperationClosed(*pin->get()))) {
        pin.reset();
    }
    return pin;
}

bool qore_httpclient_is_http2(QoreHttpClientObject& client, ExceptionSink* xsink) {
    bool pinned;
    std::shared_ptr<HttpConnectionPin> pin = qore_httpclient_get_open_pin(client, pinned);
    return pinned
        ? pin && pin->get()->getProtocol() == HttpClientProtocol::H2
        : qore_socket_object_private(&client).isHttp2(xsink);
}

bool qore_httpclient_is_quic(QoreHttpClientObject& client) {
    bool pinned;
    std::shared_ptr<HttpConnectionPin> pin = qore_httpclient_get_open_pin(client, pinned);
    return pinned ? pin && pin->get()->getProtocol() == HttpClientProtocol::H3 : client.isQuic();
}

int qore_httpclient_get_port(QoreHttpClientObject& client, ExceptionSink* xsink) {
    bool pinned;
    if (!qore_httpclient_get_open_pin(client, pinned)) {
        return pinned ? -1 : client.getPort();
    }
    ReferenceHolder<QoreHashNode> info(qore_httpclient_get_peer_info(client, false, xsink), xsink);
    if (*xsink) {
        // the connection was closed meanwhile; the cancellation of the thread and a limit of its sandbox, which is
        // reported once, are raised
        bool closed;
        {
            QoreStringDataHelper err(xsink->getExceptionErr());
            closed = err == "PERSISTENCE-ERROR" || err == "SOCKET-NOT-OPEN" || err == "SOCKET-GETPEERINFO-ERROR";
        }
        if (closed) {
            xsink->clear();
        }
        return -1;
    }
    QoreValue port = info->getKeyValue("port");
    return port.isNothing() ? -1 : static_cast<int>(port.getAsBigInt());
}

QoreHashNode* qore_httpclient_get_peer_info(QoreHttpClientObject& client, bool host_lookup, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getPeerInfo", xsink);
    if (!conn) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(conn->getPeerInfo(xsink, host_lookup), xsink);
    return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
}

QoreHashNode* qore_httpclient_get_socket_info(QoreHttpClientObject& client, bool host_lookup, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getSocketInfo", xsink);
    if (!conn) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(conn->getSocketInfo(xsink, host_lookup), xsink);
    return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
}

QoreStringNode* qore_httpclient_get_ssl_cipher_name(QoreHttpClientObject& client, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getSSLCipherName", xsink);
    if (!conn) {
        return nullptr;
    }
    SimpleRefHolder<QoreStringNode> rv(conn.quicSession()
        ? conn->getQuicSSLCipherName(conn.quicSession(), xsink)
        : conn.priv().getSSLCipherNameString(xsink));
    return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
}

QoreStringNode* qore_httpclient_get_ssl_cipher_version(QoreHttpClientObject& client, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getSSLCipherVersion", xsink);
    if (!conn) {
        return nullptr;
    }
    SimpleRefHolder<QoreStringNode> rv(conn.quicSession()
        ? conn->getQuicSSLCipherVersion(conn.quicSession(), xsink)
        : conn.priv().getSSLCipherVersionString(xsink));
    return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
}

QoreStringNode* qore_httpclient_get_alpn_protocol(QoreHttpClientObject& client, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getAlpnProtocol", xsink);
    if (!conn) {
        return nullptr;
    }
    if (conn.quicSession()) {
        // an HTTP/3 connection exists only if the server selected this protocol (RFC 9114 section 3.1); the cipher,
        // which every session has, tells if this one still exists
        SimpleRefHolder<QoreStringNode> cipher(conn->getQuicSSLCipherName(conn.quicSession(), xsink));
        return conn.check(static_cast<bool>(cipher), true) ? nullptr : new QoreStringNode("h3");
    }
    SimpleRefHolder<QoreStringNode> rv(conn.priv().getAlpnProtocol(xsink));
    if (!rv && !*xsink && conn.isPinned()) {
        // a server can select no protocol: the cipher, which every TLS connection has, tells if this one still exists
        SimpleRefHolder<QoreStringNode> cipher(conn.priv().getSSLCipherNameString(xsink));
        conn.check(static_cast<bool>(cipher), true);
        return nullptr;
    }
    return conn.check(static_cast<bool>(rv), false) ? nullptr : rv.release();
}

QoreObject* qore_httpclient_get_remote_certificate(QoreHttpClientObject& client, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getRemoteCertificate", xsink);
    if (!conn) {
        return nullptr;
    }
    if (!conn.isPinned()) {
        ReferenceHolder<QoreObject> rv(conn.priv().getRemoteCertificate(xsink), xsink);
        return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
    }
    // captureRemoteCertificates() is a setting of the client's own socket: the certificate is read from the connection
    SimpleRefHolder<BinaryNode> der(conn.quicSession()
        ? conn.priv().getQuicPeerCertificateDer(conn.quicSession(), xsink)
        : conn.priv().getPeerCertificateDer(xsink));
    if (conn.check(static_cast<bool>(der), true) || !der) {
        return nullptr;
    }
    SimpleRefHolder<QoreSSLCertificate> cert(new QoreSSLCertificate(*der, xsink));
    if (*xsink) {
        return nullptr;
    }
    // each call creates an object, which belongs to the calling code
    QoreObject* rv = qore_new_caller_object(runtime_get_stack_object(), QC_SSLCERTIFICATE, getProgram(), *cert);
    // the object's now
    cert.release();
    return rv;
}

BinaryNode* qore_httpclient_get_tls_exporter(QoreHttpClientObject& client, QoreTlsExporterArgs&& args,
        ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "getTlsExporter", xsink);
    if (!conn) {
        return nullptr;
    }
    SimpleRefHolder<BinaryNode> rv(conn.quicSession()
        ? conn.priv().getQuicTlsExporter(conn.quicSession(), std::move(args), xsink)
        : conn.priv().getTlsExporter(std::move(args), xsink));
    bool unknown = false;
    if (*xsink && conn.isPinned() && conn.usesTls()) {
        QoreStringDataHelper err(xsink->getExceptionErr());
        unknown = err == "TLS-EXPORTER-ERROR";
    }
    if (unknown) {
        // the exception is the same for arguments that the connection refuses and for a connection that has ended: the
        // cipher, which every TLS connection has, tells if this one still exists
        ExceptionSink cipher_xsink;
        SimpleRefHolder<QoreStringNode> cipher(conn.quicSession()
            ? conn->getQuicSSLCipherName(conn.quicSession(), &cipher_xsink)
            : conn.priv().getSSLCipherNameString(&cipher_xsink));
        cipher_xsink.clear();
        if (!cipher) {
            xsink->clear();
        }
    }
    return conn.check(static_cast<bool>(rv), true) ? nullptr : rv.release();
}

long qore_httpclient_verify_peer_certificate(QoreHttpClientObject& client, ExceptionSink* xsink) {
    HttpClientInfoConnection conn(client, "verifyPeerCertificate", xsink);
    if (!conn) {
        return -1;
    }
    long rv = conn.quicSession()
        ? conn.priv().verifyQuicPeerCertificate(conn.quicSession(), xsink)
        : conn.priv().verifyPeerCertificate(xsink);
    return conn.check(rv != -1, true) ? -1 : rv;
}

void QoreHttpClientObject::setSecure(bool is_secure) {
    ExceptionSink xsink;
    qore_httpclient_set_secure(*this, is_secure, &xsink);
}

bool QoreHttpClientObject::isSecure() const {
    // setURL() and setSecure() write the flag under the client's lock (qore#9516)
    AutoLocker al(priv->m);
    return http_priv->connection.ssl;
}

void QoreHttpClientObject::setProxySecure(bool is_secure) {
    lock();
    http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9509)
    http_priv->proxy_connection.ssl = is_secure;
    unlock();
}

bool QoreHttpClientObject::isProxySecure() const {
    // setProxySecure() writes the flag under the client's lock (qore#9516)
    AutoLocker al(priv->m);
    return http_priv->proxy_connection.ssl;
}

int QoreHttpClientObject::connect(ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "connect", xsink);
    if (*xsink) {
        return -1;
    }
    qore_socket_private* close_priv = nullptr;
    // released after the lock, also if the copy below cannot be made (qore#9677)
    std::shared_ptr<HttpConnectionPin> old_pin;
    SafeLocker sl(priv->m);

    if (priv->checkNonBlock(xsink)) {
        return -1;
    }

    // Connect through the conn_mgr and keep the ready connection in the pool.
    // Regular HTTP sends also use the conn_mgr, so extracting the socket here
    // would strand constructor-time eager connects on a connection that the
    // subsequent request path cannot reuse.
    // an explicit connect is not one of the implicit reconnections that a persistent client refuses: the client is
    // not persistent afterwards; the pin is taken before the copy, so that the connect is not one of a pinned request
    // (qore#9677)
    old_pin = http_priv->takePinUnlocked();
    // one consistent copy of the URL and proxy URL, taken under the client's lock: the connection is made with the
    // copy only, so that a setURL() or setProxyURL() in another thread meanwhile cannot give it the host of one URL
    // and the port or scheme of another (qore#9509)
    ClientUrlSnapshot snap = http_priv->snapshotClientUrlUnlocked();
    close_priv = http_priv->disconnect_unlocked_prepare_close();
    sl.unlock();
    old_pin.reset();
    qore_httpclient_priv::closeReferencedSocket(close_priv);
#ifdef DEBUG
    http_priv->debugSetUrlAfterSnapshot();
#endif
    return http_priv->connectViaConnMgr(snap, xsink, false);
}

void QoreHttpClientObject::disconnect() {
    http_priv->disconnectClient(true);
}

void qore_httpclient_priv::parseAltSvc(const char* value, const char* host, int port) {
    // Parse Alt-Svc header: h3=":443"; ma=3600, h3-29=":443"; ma=3600
    // We only care about h3= entries (not h3-29 or other drafts)
    // NOTE: alternate hostnames (e.g. h3="other.host:443") are ignored per RFC 7838;
    // only the port is extracted.  CDN redirect scenarios would need hostname support.
    const char* p = value;
    while (*p) {
        // Skip whitespace
        while (*p && qore_isspace(*p)) {
            ++p;
        }
        if (!*p) {
            break;
        }

        // Check for "clear" directive
        if (!strncmp(p, "clear", 5)) {
            // Clear all Alt-Svc entries for this origin
            std::string origin = std::string(host) + ":" + std::to_string(port);
            std::lock_guard<std::mutex> al(alt_svc_lock);
            alt_svc_cache.erase(origin);
            return;
        }

        // Parse protocol-id=alt-authority
        const char* proto_start = p;
        while (*p && *p != '=') {
            ++p;
        }
        if (!*p) {
            break;
        }
        std::string proto(proto_start, p - proto_start);
        ++p; // skip '='

        // Parse quoted alt-authority: ":<port>"
        if (*p != '"') {
            // Skip to next entry
            while (*p && *p != ',') {
                ++p;
            }
            if (*p == ',') {
                ++p;
            }
            continue;
        }
        ++p; // skip opening quote

        // Parse ":port"
        int alt_port = 0;
        if (*p == ':') {
            ++p;
            long val = strtol(p, nullptr, 10);
            alt_port = (val > 0 && val <= 65535) ? static_cast<int>(val) : 0;
            while (*p && *p != '"') {
                ++p;
            }
        } else {
            // Parse host:port format (RFC 7838 alt-authority)
            int alt_port_val = 0;
            if (*p == '[') {
                // IPv6 bracketed: [addr]:port
                while (*p && *p != ']' && *p != '"') {
                    ++p;
                }
                if (*p == ']') {
                    ++p;
                    if (*p == ':') {
                        long val = strtol(p + 1, nullptr, 10);
                        alt_port_val = (val > 0 && val <= 65535) ? static_cast<int>(val) : 0;
                    }
                }
                while (*p && *p != '"') {
                    ++p;
                }
            } else {
                const char* colon = nullptr;
                while (*p && *p != '"') {
                    if (*p == ':') {
                        colon = p;
                    }
                    ++p;
                }
                if (colon) {
                    long val = strtol(colon + 1, nullptr, 10);
                    alt_port_val = (val > 0 && val <= 65535) ? static_cast<int>(val) : 0;
                }
            }
            alt_port = alt_port_val;
        }
        if (*p == '"') {
            ++p;
        }

        // Parse optional parameters (ma=, persist=, etc.)
        int64 max_age = 86400; // default: 24 hours per RFC 7838
        while (*p && *p != ',') {
            // Skip whitespace and semicolons
            while (*p && (*p == ';' || qore_isspace(*p))) {
                ++p;
            }
            if (!strncmp(p, "ma=", 3)) {
                p += 3;
                long long val = strtoll(p, nullptr, 10);
                // Clamp to [0, 86400*100] per RFC 7838 (max ~100 days)
                if (val < 0) {
                    val = 0;
                } else if (val > 8640000) {
                    val = 8640000;
                }
                max_age = val;
                while (*p && *p != ';' && *p != ',') {
                    ++p;
                }
            } else {
                // Skip unknown parameter
                while (*p && *p != ';' && *p != ',') {
                    ++p;
                }
            }
        }
        if (*p == ',') {
            ++p;
        }

        // Only store h3 (not h3-29 or other draft versions)
        if (proto == "h3" && alt_port > 0) {
            std::string origin = std::string(host) + ":" + std::to_string(port);
            std::lock_guard<std::mutex> al(alt_svc_lock);
            auto it = alt_svc_cache.find(origin);
            if (it != alt_svc_cache.end()) {
                // Update port and expiry but preserve retry_after backoff
                it->second.port = alt_port;
                it->second.expiry = altSvcNow() + max_age;
            } else {
                alt_svc_cache[origin] = AltSvcEntry{alt_port, altSvcNow() + max_age, 0};
            }
        }
    }
}

std::optional<qore_httpclient_priv::AltSvcEntry> qore_httpclient_priv::lookupAltSvc(const char* host, int port) {
    std::string origin = std::string(host) + ":" + std::to_string(port);
    std::lock_guard<std::mutex> al(alt_svc_lock);
    auto it = alt_svc_cache.find(origin);
    if (it == alt_svc_cache.end()) {
        return std::nullopt;
    }
    // Check if entry has expired
    int64 now = altSvcNow();
    if (it->second.expiry <= now) {
        alt_svc_cache.erase(it);
        return std::nullopt;
    }
    // Check if retry backoff is active (after QUIC failure)
    if (it->second.retry_after > now) {
        return std::nullopt;
    }
    return it->second;
}

// Synchronous QUIC connect + handshake for the HTTPClient send path.
// This is analogous to TCP connect + TLS handshake: it blocks under msock->m
// until the handshake completes or times out.  The asynchronous (poll-based)
// path uses SocketQuicClientPollOperation instead.
void check_headers(const char* str, int len, bool &multipart, QoreHashNode& ans, const QoreEncoding *enc,
        ExceptionSink* xsink) {
    // see if the string starts with "multipart/"
    if (!multipart) {
        if (len > 10 && !qore_ascii_strncasecmp(str, "multipart/", 10)) {
            ans.setKeyValue("_qore_multipart", new QoreStringNode(str + 10, len - 10, enc), xsink);
            multipart = true;
        }
    } else {
        if (len > 9 && !qore_ascii_strncasecmp(str, "boundary=", 9))
            ans.setKeyValue("_qore_multipart_boundary", new QoreStringNode(str + 9, len - 9, enc), xsink);
        else if (len > 6 && !qore_ascii_strncasecmp(str, "start=", 6))
            ans.setKeyValue("_qore_multipart_start", new QoreStringNode(str + 6, len - 6, enc), xsink);
    }
}

//! Abandons a streaming request on its connection when it goes out of scope, unless it is disarmed
/** A caller that stops reading the response of a streaming request before the response ends, because of an error, a
    timeout, a cancellation or a redirect, closes the response's channel, and the connection would go on receiving the
    rest of the response with no reader: without end for an endless stream such as a server-sent event stream, and an
    HTTP/1 connection could serve no other request in the meantime.  The request is abandoned as
    HttpClientConnectionManagerBase::request() abandons a request whose wait ends without a response: an exchange that
    is still in progress is stopped, and an HTTP/1 connection, which cannot resynchronize in the middle of a response,
    is closed and evicted from the pool.  A request whose response has ended is not affected.
*/
class StreamAbandonGuard {
public:
    DLLLOCAL StreamAbandonGuard(HttpClientConnectionManagerBase& mgr, HttpClientConnectionBase* conn,
            int64_t stream_id) : mgr(mgr), conn(conn), stream_id(stream_id) {
    }

    DLLLOCAL ~StreamAbandonGuard() {
        if (conn) {
            mgr.abandonRequest(conn, stream_id);
        }
    }

    //! The response has been received, or its reads are left to another part of the client
    DLLLOCAL void disarm() {
        conn = nullptr;
    }

    DLLLOCAL StreamAbandonGuard(const StreamAbandonGuard&) = delete;
    DLLLOCAL StreamAbandonGuard& operator=(const StreamAbandonGuard&) = delete;

private:
    HttpClientConnectionManagerBase& mgr;
    //! the connection that the request was submitted on, referenced by the caller, or nullptr when disarmed
    HttpClientConnectionBase* conn;
    int64_t stream_id;
};

//! The most data of a response that is not used that is read so that its connection can send the next message
static constexpr int64 MaxUnusedResponseSize = 1024 * 1024;

//! Returns the limit for the data that is read of a response that is not used (qore#9677)
/** @param max_response_body_size the client's maximum response body size, which applies if it is smaller; 0 = none
*/
static int64 get_max_unused_response_size(int64 max_response_body_size) {
    return max_response_body_size > 0 ? std::min(max_response_body_size, MaxUnusedResponseSize)
        : MaxUnusedResponseSize;
}

//! Reads the rest of a streamed response whose content is not used, a redirect or an authentication challenge, so that
//! its connection can send the next message (qore#9677)
/** @param channel the channel of the response
    @param h the part of the response that was read last, which can be its end
    @param max_size the most data that is read
    @param timeout_ms the longest time for the whole rest in milliseconds; <= 0: no limit
    @param xsink raises an exception if the wait for the data was cancelled

    @return true if the response was read to its end, false if not: a limit was exceeded, the connection was closed, or
    an exception was raised
*/
static bool read_unused_response(QoreChannel& channel, const QoreHashNode* h, int64 max_size, int timeout_ms,
        ExceptionSink* xsink) {
    const int64 deadline_us = timeout_ms > 0 ? q_get_monotonic_us() + (int64)timeout_ms * 1000 : 0;
    int64 size = 0;
    ValueHolder rv(xsink);
    while (true) {
        if (h) {
            if (!h->getKeyValue("err").isNullOrNothing()) {
                return false;
            }
            QoreValue body = h->getKeyValue("body");
            if (body.getType() == NT_BINARY) {
                size += body.get<const BinaryNode>()->size();
            }
            if (h->getKeyValue("end_stream").getAsBool()) {
                return true;
            }
            if (size > max_size) {
                return false;
            }
        }
        int wait_ms = 0;
        if (deadline_us) {
            int64 left_us = deadline_us - q_get_monotonic_us();
            if (left_us <= 0) {
                return false;
            }
            wait_ms = (int)((left_us + 999) / 1000);
        }
        bool timed_out = false;
        bool has_value = false;
        rv = channel.recv(wait_ms, xsink, timed_out, has_value);
        if (*xsink || timed_out || !has_value) {
            return false;
        }
        h = rv->getType() == NT_HASH ? rv->get<const QoreHashNode>() : nullptr;
    }
}

//! Ends the connection of a streamed request that a 101 response ended (qore#7487)
/** The request asked for a protocol upgrade with an \c Upgrade header (a 101 response to any other request fails it,
    qore#7483), and the client operation ended its response with the 101 header, which has no content: the data that
    follows on the connection is that of the new protocol.  HTTPClient has no way to give the connection of a streamed
    request to its caller (a non-streamed WebSocket upgrade, whose socket the client takes over, does not get here), so
    the connection is closed and evicted from the pool, and the next request takes a new one, as after a 101 response
    to a request that is not streamed.

    @param mgr the connection manager of the client
    @param conn the connection of the request
    @param channel the channel of the response
    @param channel_kept true if the channel is kept for the reads of the body (sendAndStream()): it is closed first, so
    that its reader is given the end of the response that the client operation delivered, or that it does not deliver
    any more, and never the error of the connection closed here
*/
static void end_switched_connection(HttpClientConnectionManagerBase& mgr, HttpClientConnectionBase* conn,
        QoreChannel* channel, bool channel_kept) {
    assert(conn);
    if (channel_kept) {
        channel->close();
    }
    ExceptionSink close_xsink;
    mgr.closeAndEvict(conn, &close_xsink);
    close_xsink.clear();
}

//! Ends the connection of a streamed request with end_switched_connection() when it goes out of scope after a 101
//! response, on every path: also when the request fails after the 101 response, such as in a receive callback
class SwitchedConnectionGuard {
public:
    //! Creates the guard
    /** @param mgr the connection manager of the client
        @param conn the connection of the request, referenced by the caller for the lifetime of the guard
        @param channel the channel of the response, referenced by the caller for the lifetime of the guard
        @param code the status code of the response, which the request sets when it receives the response header
        @param channel_kept true if the channel is kept for the reads of the body (sendAndStream())
    */
    DLLLOCAL SwitchedConnectionGuard(HttpClientConnectionManagerBase& mgr, HttpClientConnectionBase* conn,
            QoreChannel* channel, const int& code, const bool& channel_kept) : mgr(mgr), conn(conn),
            channel(channel), code(code), channel_kept(channel_kept) {
    }

    DLLLOCAL ~SwitchedConnectionGuard() {
        if (code == 101) {
            end_switched_connection(mgr, conn, channel, channel_kept);
        }
    }

    DLLLOCAL SwitchedConnectionGuard(const SwitchedConnectionGuard&) = delete;
    DLLLOCAL SwitchedConnectionGuard& operator=(const SwitchedConnectionGuard&) = delete;

private:
    HttpClientConnectionManagerBase& mgr;
    HttpClientConnectionBase* conn;
    QoreChannel* channel;
    const int& code;
    const bool& channel_kept;
};

QoreHashNode* qore_httpclient_priv::send_internal_conn_mgr(ExceptionSink* xsink, const char* mname,
        const char* meth, const char* mpath, const QoreHashNode* headers, const QoreStringNode* msg_body,
        const void* data, unsigned size, const ResolvedCallReferenceNode* send_callback, bool getbody,
        QoreHashNode* info, int timeout_ms, const ResolvedCallReferenceNode* recv_callback,
        QoreObject* obj, OutputStream* os, InputStream* is, size_t max_chunk_size,
        const ResolvedCallReferenceNode* trailer_callback, bool streaming,
        const HttpRequestTarget* request_target, int pre_encoded_override) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", mname, xsink);
    if (*xsink) {
        return nullptr;
    }

    // the client's URL: the origin of the client's credentials and of its TLS settings that are bound to an origin;
    // for a request that selected its own URL, the copy that the URL was resolved against (qore#9281)
    // (one consistent copy under the client's lock, so that a setURL() in another thread meanwhile cannot give the
    // request the target of one URL and the credentials of another; qore#9291)
    ClientUrlSnapshot client_snapshot = request_target ? request_target->client_snapshot
        : snapshotClientUrl();
    const con_info& client_connection = client_snapshot.conn;
    con_info this_connection = request_target ? request_target->conn : client_connection;
#ifdef DEBUG
    if (!request_target) {
        debugSetUrlAfterSnapshot();
    }
#endif

    // Build path
    QoreString pathstr(client_snapshot.enc ? client_snapshot.enc : QCS_UTF8);
    bool path_already_encoded = false;

    // A request that selected its own URL is sent to the target it names; the client's URL is unchanged, and
    // the target is already resolved and percent-encoded
    bool cross_origin = false;
    if (request_target) {
        mpath = request_target->target.c_str();
        path_already_encoded = true;
        cross_origin = !is_same_origin(client_connection, this_connection);
    }

    bool bodyp = false;
    meth = checkMethod(xsink, meth, bodyp);
    if (*xsink) {
        return nullptr;
    }

    if (!timeout_ms) {
        timeout_ms = client_snapshot.timeout;
    }

    // Snapshot the declared sensitive headers under lock before building request headers and redirect chain
    http_sensitive_header_set_t effective_sensitive_headers = copySensitiveHeaders();

    // Build request headers
    bool keep_alive = true;
    bool host_override = false;
    ReferenceHolder<QoreHashNode> nh(getRequestHeaders(xsink, headers,
        msg_body ? msg_body->getEncoding() : nullptr, (data && size), false,
        keep_alive, host_override, cross_origin, effective_sensitive_headers.get(), &client_connection,
        client_snapshot.proxy.has_url(), client_snapshot.default_headers.get(), client_snapshot.effective_enc), xsink);
    if (*xsink) {
        return nullptr;
    }

    // Prepare body pointer
    const void* body_ptr = nullptr;
    size_t body_len = 0;
    if (msg_body && msg_body->size()) {
        body_ptr = msg_body->c_str();
        body_len = msg_body->size();
    } else if (data && size) {
        body_ptr = data;
        body_len = size;
    }

    // Redirect + auth retry loop; the headers the request carries are bound to the origin it targets, while the
    // credentials configured on the client stay bound to the origin of the client's URL
    HttpRedirectChain chain(this_connection, client_connection, std::move(effective_sensitive_headers));
    // a request that sendUrl() sends to another origin than the client's uses none of the client's credentials, also
    // where a redirect leads back to the client's origin (qore#9281)
    chain.started_at_other_origin = cross_origin;
    chain.init(**nh, xsink);
    if (*xsink) {
        return nullptr;
    }
    // a streamed request body cannot be sent again for a redirect that repeats the request
    bool stream_body = send_callback || is;
    // set once a request that an HTTP/3 connection did not deliver has been repeated on a new connection (qore#6930)
    bool undelivered_h3_retried = false;
    // progress state for repeating a request whose manager was retired before it got a connection (qore#7741, #9674)
    bool retried_same_gen = false;
    bool force_own_mgr = false;
    // the end of the time in which a request that has no connection yet is repeated.  It does not reduce the timeout of
    // a request that has been submitted: that one limits the time in which no data of the request is sent or received,
    // so it starts with each request that is submitted.  It is set for each request of the chain, so a redirect and the
    // answer to an authentication challenge have the whole time, but not for a repetition that it limits
    int64 request_deadline_us = 0;
    // true if the next request is a repetition that request_deadline_us limits
    bool repeat_on_new_mgr = false;
    // the connection of a persistent client: the only one that this request, its redirects and its authentication
    // retries can be sent on; none of the repetitions on a new connection below is made (qore#9677)
    HttpConnectionPin* pin = client_snapshot.pin.get();
    // requests that the connection cannot serve at the same time wait for each other: every one on an HTTP/1.x
    // connection, and those with a streamed body on the others
    HttpConnectionPin::Turn pin_turn;
    if (pin && (stream_body || pin->get()->getProtocol() == HttpClientProtocol::H1)) {
        if (pin_turn.take(*pin, timeout_ms, xsink)) {
            return nullptr;
        }
    }
    // Closes the channel of a redirect or an authentication challenge whose content is not used; true if the response
    // was read to its end, so that nothing of it is left to abandon.  An HTTP/1.x connection can send the next message
    // only then, and the next message of a persistent client can be sent on no other connection (qore#9677).  The rest
    // of the response is read only for such a client: another one takes another connection, and does not wait for a
    // server that sends the rest late or without end.  On an HTTP/2 or HTTP/3 connection, only the stream of the
    // response is abandoned.  If the rest exceeds a limit, the connection is closed when the request is abandoned, and
    // the next message raises PERSISTENCE-ERROR
    auto end_unused_response = [&](QoreChannel& ch, HttpClientConnectionBase* conn, const QoreHashNode* h) -> bool {
        bool ended = pin && conn->getProtocol() == HttpClientProtocol::H1
            && read_unused_response(ch, h, get_max_unused_response_size(client_snapshot.max_response_body_size),
                timeout_ms, xsink);
        ch.close();
        return ended;
    };
    // the manager that the last pass of the request used
    std::shared_ptr<HttpClientConnectionManagerBase> last_mgr;
    bool has_body = stream_body || body_len;
    // the request target of a redirect; already percent-encoded
    std::string redirect_target;
    bool auth_retried = false;
    // true once a streaming request has been repeated on a new connection
    bool stream_retried = false;
    std::string location_storage;
    const char* location = nullptr;
    ReferenceHolder<QoreHashNode> ans(xsink);
    // the headers of the last response with lower-case names, as received
    ReferenceHolder<QoreHashNode> resp_headers(xsink);
    ValueHolder response_protocol(xsink);
    // what the event with the header of a streamed response held after it (qore#9718)
    ResponseEventRest stream_rest;
    auto set_response = [&](QoreHashNode* raw) {
        // Only the manager's response metadata identifies the transport. Keep it across the
        // redirect loop independently of the response hash exposed to the caller.
        response_protocol = raw->getKeyValue("protocol").refSelf();
        resp_headers = get_response_headers_ref(raw);
        ans = transformConnMgrResponse(raw, xsink);
        if (streaming) {
            // the reads of the body give them (keep_streaming_channel()); the response hash has no other reference yet
            stream_rest.set(**ans);
            ans->removeKey("body", xsink);
            ans->removeKey("trailers", xsink);
        }
    };
    // keeps the channel of a streamed response and the rest of its first event for the reads of the body (qore#9718)
    auto keep_streaming_channel = [&](QoreChannel& channel) {
        QoreValue ct = ans->getKeyValue("_qore_orig_content_type");
        if (ct.getType() != NT_STRING) {
            ct = ans->getKeyValue("content-type");
        }
        std::string content_type = getBodyContentType(**ans, ct);
        AutoLocker al(msock->m);
        keepStreamingChannel(channel, content_type, stream_rest);
    };
    int code = 0;

    while (true) {
        if (repeat_on_new_mgr) {
            repeat_on_new_mgr = false;
        } else if (timeout_ms > 0) {
            request_deadline_us = q_get_monotonic_us() + (int64)timeout_ms * 1000;
        }
        // checked before anything of the request is reported; decided when the connection is acquired
        if (pin) {
            if (pin->isDead()) {
                qore_http_manager_ops::raisePinnedClosed(xsink);
                return nullptr;
            }
            // the target of sendUrl(), or of a redirect
            if (!is_same_origin(client_connection, this_connection)) {
                raisePinnedOther(xsink, "a request to another origin than the client's");
                return nullptr;
            }
        }
        const bool effective_pre_encoded = pre_encoded_override >= 0
            ? (pre_encoded_override != 0)
            : client_snapshot.pre_encoded_urls;
        const char* msgpath = getMsgPath(xsink, this_connection, mpath, pathstr, path_already_encoded,
            &client_snapshot.default_path, effective_pre_encoded);
        if (*xsink) {
            return nullptr;
        }
        const std::string cur_target = msgpath && msgpath[0] ? msgpath : "/";

        // Determine scheme
        const char* scheme = this_connection.ssl ? "https" : "http";

        // Populate request-uri and request headers in info hash
        if (info) {
            std::string target_buf;
            info->setKeyValue("request-uri", new QoreStringNodeMaker("%s %s HTTP/%s", meth,
                get_reported_request_target(meth, msgpath, target_buf), client_snapshot.http11 ? "1.1" : "1.0"), xsink);
            if (*xsink) {
                return nullptr;
            }
            // Store a copy of the request headers with Host header added
            // (matching legacy send_internal behavior).  Host is added only
            // to the info copy — the poll op's submitRequest builds its own
            // Host header on the wire from the target host:port.
            ReferenceHolder<QoreHashNode> info_headers(nh->copy(), xsink);
            if (!host_override) {
                info_headers->setKeyValue("Host",
                    getHostHeaderValueUnlocked(this_connection), xsink);
            }
            info->setKeyValue("headers", info_headers.release(), xsink);
            if (*xsink) {
                return nullptr;
            }
            // the URL of the request being sent: the URL that produced the response once the chain completes
            info->setKeyValue("effective-url", new QoreStringNode(get_request_url(this_connection, cur_target,
                meth)), xsink);
            if (*xsink) {
                return nullptr;
            }
        }

        // Alt-Svc HTTP/3 opportunistic upgrade: if we cached an h3
        // Alt-Svc entry for this origin (from a prior H1/H2 response
        // over TLS), reset the conn_mgr with the H3 protocol so
        // subsequent dispatches use QUIC.  The conn_mgr itself has a
        // fixed protocol per instance and doesn't auto-migrate, so
        // the upgrade happens here at the per-request boundary.  On
        // QUIC failure the Alt-Svc cache entry is marked with a 5
        // minute backoff in mgr.request's error handling so repeated
        // requests don't keep retrying H3.
        // a request that selects its own target (sendUrl()) changes nothing on the client: not its connection
        // manager, nor its protocol state (qore#7720)
        bool attempted_h3_upgrade = false;
        // the number of the upgrade made, for its fallback (qore#9509)
        uint64_t upgrade_epoch = 0;
        // a request of a persistent client stays on the connection that it has (qore#9677)
        if (!pin && !request_target && !this_connection.is_unix && !http3_active
                && http3_mode != HTTP3_MODE_DISABLED && this_connection.ssl) {
            // the manager that the decision is made for: another thread's request can change it meanwhile
            std::shared_ptr<HttpClientConnectionManagerBase> cur_mgr = getConnMgrIfPresent();
            auto alt = lookupAltSvc(this_connection.host.c_str(),
                this_connection.port);
            // the existing (H1/H2/NEG) conn_mgr is replaced and retired, so that getConnMgr() below allocates a fresh
            // H3 conn_mgr and the requests in progress on the old one complete; a request of another thread that
            // made the change first makes this one use its manager (qore#7741)
            if (alt.has_value() && replaceConnMgrIf(cur_mgr, true, client_snapshot.settings_gen, &upgrade_epoch)) {
                attempted_h3_upgrade = true;
#ifdef DEBUG
                // count the opportunistic HTTP/3 upgrades attempted, so a test can confirm a request took this path
                // (qore#7247)
                QoreHttpClientDrainDebug::get().alt_svc_upgrades.fetch_add(1, std::memory_order_acq_rel);
#endif
            }
        }

        // Submit request via conn_mgr
        uint64_t disconnect_gen = NoDisconnectGen;
        bool mgr_is_own = false;
        std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder = getConnMgr(client_snapshot, xsink, false,
            &disconnect_gen, force_own_mgr, &mgr_is_own);
        if (*xsink || !mgr_holder) {
            return nullptr;
        }
        last_mgr = mgr_holder;
        std::shared_ptr<HttpClientConnectionManagerBase> xo_mgr_holder;
        // a request that its manager refused (HTTPCLIENT-SHUTDOWN, raised only when a connection is acquired, before
        // anything is sent) because another thread of the client replaced and retired it meanwhile is repeated on the
        // client's current or snapshot-owned manager, within its timeout; not when the client is disconnected
        // (qore#7741, qore#9674).  Checks isShutdown() on the manager actually used (xo_mgr_holder when set, else
        // mgr_holder) while comparing getConnMgrIfPresent() against mgr_holder.
        auto repeat_on_retired_mgr = [&]() -> bool {
            repeat_on_new_mgr = shouldRetryOnRetiredMgr(xsink, pin, mgr_holder, mgr_is_own, disconnect_gen,
                request_deadline_us, retried_same_gen, force_own_mgr, false, xo_mgr_holder);
            return repeat_on_new_mgr;
        };
        // each request of the chain whose origin is not the client's (a target that sendUrl() selects, or a redirect
        // target) is sent without the TLS settings bound to the client's origin, on connections of their own, and a
        // request of the chain to the client's origin with them (qore#9201, qore#9281), except that a redirect back
        // there from a target of sendUrl() on another origin is made without the client certificate and key, while
        // the pinned certificate and the client's verification settings still apply there (see
        // HttpRedirectChain::started_at_other_origin); the origin is compared only after a redirect or for a target
        // of sendUrl() on another origin, as the first request of the client's own targets the client's origin; a
        // manager that another thread replaced meanwhile raises HTTPCLIENT-SHUTDOWN, and the request is repeated on
        // the client's current manager
#ifdef DEBUG
        // a test of the repetition of a request on the client's new manager has the manager replaced once before a
        // request of the chain with dbg_http_client_replace_manager_before_hop() (qore#9281)
        {
            int hop = chain.count;
            if (QoreHttpClientDrainDebug::get().replace_manager_before_hop.compare_exchange_strong(hop, -1,
                    std::memory_order_acq_rel)) {
                replaceConnMgrIf(mgr_holder, http3_active.load(), settings_gen.load(std::memory_order_acquire));
            }
        }
#endif
        if (cross_origin || chain.count) {
            bool client_origin = is_same_origin(chain.credential_origin, this_connection);
            if (!client_origin || chain.started_at_other_origin) {
                xo_mgr_holder = getCrossOriginConnMgr(mgr_holder, xsink, client_origin);
                if (*xsink || !xo_mgr_holder) {
                    if (shouldRetryOnRetiredMgr(xsink, pin, mgr_holder, mgr_is_own, disconnect_gen,
                            request_deadline_us, retried_same_gen, force_own_mgr, true)) {
                        repeat_on_new_mgr = true;
                        continue;
                    }
                    return nullptr;
                }
            }
        }
        HttpClientConnectionManagerBase& mgr = xo_mgr_holder ? *xo_mgr_holder : *mgr_holder;

        // Report the send event before the request is handed to the connection manager, as the socket
        // does before it writes a request message.  Each attempt of a redirect or authentication chain
        // reports its own event, as in the legacy path.
        if (event_sink->active()) {
            QoreString req_line;
            std::string target_buf;
            req_line.sprintf("%s %s HTTP/%s", meth, get_reported_request_target(meth, msgpath, target_buf),
                client_snapshot.http11 ? "1.1" : "1.0");
            event_sink->sendMessage(req_line, *nh);
        }

        if (stream_body) {
            // Streaming send path: use chunked TE with incremental body push
            // streaming_recv also set when streaming=true (sendAndStream) to
            // use Channel-based delivery for the response
            bool streaming_recv = (recv_callback || os || streaming) ? true : false;

            // Acquire connection manually (can't use mgr.request() because
            // body must be pushed between submit and future-get)
            HttpClientConnectionBase* conn = acquireRequestConnection(mgr, pin, this_connection, true, xsink);
            if (!conn || *xsink) {
                if (repeat_on_retired_mgr()) {
                    continue;
                }
                return nullptr;
            }
            // The acquire returns a strong ref — the I/O thread may fire onConnectionClosed
            // (which derefs the pool's ref) while we're blocking on pushSendData
            // or the Future/Channel wait.
            ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
            // the stream and streaming-send reservation of the acquire is released once, by this code (qore#7309)
            HttpStreamReservation reservation(conn, true);
            auto close_and_evict_conn = [&]() {
                ExceptionSink close_xsink;
                mgr.closeAndEvict(conn, &close_xsink);
                close_xsink.clear();
            };
            auto close_and_evict_if_unusable = [&]() {
                if (conn->getProtocol() == HttpClientProtocol::H1 || conn->isClosed()) {
                    close_and_evict_conn();
                }
            };
            // ends the sending of a body that is not complete.  The regular end is not sent: the server would take the
            // data that it has for the whole body.  The request is given up when the caller returns: the connection
            // is closed (HTTP/1.1), or the stream is reset (HTTP/2 and HTTP/3; qore#9734)
            auto end_incomplete_send = [&]() {
                conn->finishStreamingSend();
            };

            // Ensure the connection is ready
            conn->waitForReadyOrError(timeout_ms, xsink);
            if (*xsink || conn->isClosed()) {
                if (!*xsink) {
                    xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR",
                        "connection closed before streaming send request");
                }
                replacePinnedUnsentError(pin, xsink);
                close_and_evict_conn();
                return nullptr;
            }

            // Submit streaming send request via virtual dispatch (H1/H2/H3)
            QoreChannel* channel_raw = nullptr;
            auto close_channel_raw = [&]() {
                if (channel_raw) {
                    ExceptionSink channel_xsink;
                    channel_raw->close();
                    channel_raw->deref(&channel_xsink);
                    channel_xsink.clear();
                    channel_raw = nullptr;
                }
            };
            // the submit takes the streaming-send slot of the reservation whatever its result; the stream slot is
            // released after it
            reservation.streamingSendSubmitted();
            ReferenceHolder<QoreHashNode> submit_result(
                conn->submitRequestStreamingSend(meth, msgpath, *nh,
                    streaming_recv, channel_raw, xsink, event_sink), xsink);
            reservation.release();
            if (*xsink || !submit_result) {
                replacePinnedUnsentError(pin, xsink);
                close_channel_raw();
                close_and_evict_if_unusable();
                return nullptr;
            }
            // the rest of a request body that a 101 response arrives before is written as it is pushed below, and
            // each write is bounded by the timeout of the request (qore#7503)
            if (Http1ClientConnection* h1 = dynamic_cast<Http1ClientConnection*>(conn)) {
                h1->setSwitchedSendTimeout(timeout_ms);
            }

            // From here the request is live on the I/O controller, and every
            // path out of this block that is not a delivered response has to
            // abandon it: the completion action still holds the caller's
            // Promise, the protocol still counts the stream as active, and the
            // peer is still serving an exchange nobody will read.  There are
            // many such paths (body-push errors, trailer callbacks, channel
            // recv errors and timeouts), so the cleanup is a scope guard
            // rather than a call repeated at each one.  It is disarmed at the
            // two points where the response has been delivered: the Future
            // resolved, or the response channel was handed to the caller.
            struct StreamingSendRequestGuard {
                HttpClientConnectionManagerBase& mgr;
                HttpClientConnectionBase* conn;
                int64_t stream_id;

                ~StreamingSendRequestGuard() {
                    if (stream_id >= 0) {
                        mgr.abandonRequest(conn, stream_id);
                    }
                }

                void disarm() {
                    stream_id = -1;
                }
            } ss_guard{mgr, conn,
                submit_result->getKeyValue("stream_id").getAsBigInt()};

            // the connection is in use while the body is sent, also after the end of an early response (qore#9919)
            HttpBodySendScope body_send(conn);

            // the error of a send that the end of the stream or of the connection ended: a server can send its complete
            // response before it has the whole request, and then ends the stream (RFC 9113 section 8.1, RFC 9114
            // section 4.1).  The rest of the body is not sent then, and the response decides the result: this error
            // is raised only if the response does not say how the request ended (qore#9919)
            ExceptionSink send_end_error;
            bool send_ended = false;
            ON_BLOCK_EXIT([&send_end_error]() {
                send_end_error.clear();
            });
            // checks the result of a send; 0: sent, 1: the stream has ended, stop sending, -1: error, raised
            auto check_send = [&]() -> int {
                if (!*xsink) {
                    return 0;
                }
                end_incomplete_send();
                if (is_send_end_error(conn, xsink, [&]() -> bool {
                    return channel_raw
                        ? channel_raw->isClosed() && !channel_raw->isCut()
                        : q_future_has_value(submit_result->getKeyValue("future"));
                })) {
                    send_end_error.assimilate(*xsink);
                    send_ended = true;
                    return 1;
                }
                close_channel_raw();
                close_and_evict_if_unusable();
                return -1;
            };
            // raises the error of the send if the request has no result of its own
            auto raise_send_end_error = [&]() {
                if (send_ended && send_end_error) {
                    xsink->clear();
                    xsink->assimilate(send_end_error);
                }
            };

            // Push body chunks from send_callback or InputStream
            if (send_callback) {
                while (!send_ended) {
                    ValueHolder res(send_callback->invoke(nullptr, xsink), xsink);
                    if (*xsink) {
                        end_incomplete_send();
                        close_channel_raw();
                        close_and_evict_if_unusable();
                        return nullptr;
                    }

                    bool done = false;
                    switch (res->getType()) {
                        case NT_STRING: {
                            QoreStringValueHelper str(*res);
                            if (str->empty()) {
                                done = true;
                            } else {
                                conn->pushSendData(str->c_str(), str->size(), xsink);
                                if (check_send() < 0) {
                                    return nullptr;
                                }
                            }
                            break;
                        }
                        case NT_BINARY: {
                            const BinaryNode* b = res->get<const BinaryNode>();
                            if (b->empty()) {
                                done = true;
                            } else {
                                conn->pushSendData(b->getPtr(), b->size(), xsink);
                                if (check_send() < 0) {
                                    return nullptr;
                                }
                            }
                            break;
                        }
                        case NT_NOTHING:
                        case NT_NULL:
                            done = true;
                            break;
                        default:
                            xsink->raiseException("HTTP-CLIENT-CALLBACK-ERROR",
                                "send_callback returned type '%s'; expected "
                                "'string', 'binary', or NOTHING",
                                res->getTypeName());
                            end_incomplete_send();
                            close_channel_raw();
                            close_and_evict_if_unusable();
                            return nullptr;
                    }

                    if (done) {
                        break;
                    }
                }
            } else if (is) {
                // InputStream path — use InputStream::read() directly (not
                // readHelper) to match the legacy sync path and avoid the
                // caller-thread check: StreamPipe is explicitly designed for
                // cross-thread producer/consumer use, where the caller on the
                // background thread reads from a pipe whose producer runs on
                // the foreground thread.  readHelper() would reject that
                // with STREAM-THREAD-ERROR, silently swallowed by the
                // background-thread try/catch and leaving the send empty.
                size_t chunk_size = max_chunk_size > 0 ? max_chunk_size : 65536;
                SimpleRefHolder<BinaryNode> buf(new BinaryNode);
                if (buf->preallocate(chunk_size, xsink)) {
                    end_incomplete_send();
                    close_channel_raw();
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                while (!send_ended) {
                    int64 r = is->checkCount(is->read(const_cast<void*>(buf->getPtr()), chunk_size, xsink),
                        chunk_size, xsink);
                    if (*xsink) {
                        end_incomplete_send();
                        close_channel_raw();
                        close_and_evict_if_unusable();
                        return nullptr;
                    }
                    if (r <= 0) {
                        break;
                    }
                    conn->pushSendData(buf->getPtr(), (size_t)r, xsink);
                    if (check_send() < 0) {
                        return nullptr;
                    }
                }
            }

            // Set trailers if trailer_callback is provided
            if (trailer_callback && !send_ended) {
                ValueHolder trailer_result(trailer_callback->invoke(nullptr, xsink), xsink);
                if (*xsink) {
                    end_incomplete_send();
                    close_channel_raw();
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                if (trailer_result->getType() == NT_HASH) {
                    conn->setTrailers(trailer_result->get<const QoreHashNode>(), xsink);
                    if (check_send() < 0) {
                        return nullptr;
                    }
                }
            }

            // Push end sentinel
            if (!send_ended) {
                conn->pushSendData(nullptr, 0, xsink);
                if (check_send() < 0) {
                    return nullptr;
                }
            }
            body_send.end();

            if (streaming_recv) {
                // Streaming receive: drain channel (same logic as the
                // recv_callback/os path below)
                if (!channel_raw) {
                    xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
                        "submitRequestStreamingSend result missing response channel");
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                ReferenceHolder<QoreChannel> channel(channel_raw, xsink);
                bool channel_done = false;
                // false if a redirect or an authentication challenge was not read to its end
                bool response_ended = true;
                bool got_headers = false;
                bool keep_channel_open = false;
                // a 101 response ends the request and HTTP/1.x on the connection (qore#7487)
                SwitchedConnectionGuard switched_guard(mgr, conn, *channel, code, keep_channel_open);
                // decodes a body that is delivered as it is received
                StreamedBodyDecoder body_decoder;
                // passes a body chunk to the receive callback
                auto deliver_data = [&] (QoreValue data) -> int {
                    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                    ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                    cb_arg->setKeyValue("data", data, xsink);
                    cb_arg->setKeyValue("chunked", true, xsink);
                    args->push(cb_arg.release(), xsink);
                    ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                    return *xsink ? -1 : 0;
                };
                // passes decoded body data to the receive callback
                StreamedBodyDecoder::sink_t decoded_sink = [&] (const char* data, size_t len) -> int {
                    SimpleRefHolder<BinaryNode> b(new BinaryNode);
                    b->append(data, len);
                    return deliver_data(b.release());
                };

                int64_t ch_start_us = event_sink ? q_get_monotonic_us() : 0;
                while (true) {
                    bool timed_out = false;
                    bool has_value = false;
                    HttpClientProgressWait pw(timeout_ms, channel->getHttpProgress(), conn);
                    ValueHolder rv(channel->recv(timeout_ms, xsink, timed_out, has_value, &pw), xsink);
                    if (*xsink) {
                        channel->close();
                        return nullptr;
                    }
                    if (timed_out) {
                        if (event_sink) {
                            event_sink->recordTimeoutWarning(q_get_monotonic_us(), ch_start_us,
                                channel->getPhaseState());
                        }
                        channel->close();
                        xsink->raiseException("SOCKET-TIMEOUT",
                            "timed out after %dms waiting for streaming response", timeout_ms);
                        raise_send_end_error();
                        return nullptr;
                    }
                    if (!has_value) {
                        if (!got_headers) {
                            xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                                "connection closed before response received");
                            // a cancellation of this thread that closed the connection is reported as such
                            raise_send_end_error();
                            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                        } else if (send_ended) {
                            // the response is not complete
                            channel->close();
                            raise_send_end_error();
                            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                            return nullptr;
                        }
                        break;
                    }

                    if (rv->getType() != NT_HASH) {
                        continue;
                    }
                    QoreHashNode* h = rv->get<QoreHashNode>();

                    // Check for error
                    QoreValue err_val = h->getKeyValue("err");
                    if (!err_val.isNullOrNothing()) {
                        channel->close();
                        std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
                        if (err_val.getType() == NT_STRING) {
                            QoreStringValueHelper err(err_val);
                            err_str = err->c_str();
                        }
                        QoreValue desc_val = h->getKeyValue("desc");
                        std::string desc_str = "streaming request failed";
                        if (desc_val.getType() == NT_STRING) {
                            QoreStringValueHelper desc(desc_val);
                            desc_str = desc->c_str();
                        }
                        xsink->raiseExceptionArg(err_str.c_str(), h->getKeyValue("arg").refSelf(), "%s",
                            desc_str.c_str());
                        // a cancellation of this thread that ended the request first is reported as such
                        qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                        close_and_evict_if_unusable();
                        return nullptr;
                    }

                    // Check for response headers
                    QoreValue sc_val = h->getKeyValue("status_code");
                    if (!sc_val.isNullOrNothing() && !got_headers) {
                        got_headers = true;
                        set_response(h);
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                        code = (int)sc_val.getAsBigInt();

                        if (processContentType(xsink, **ans)) {
                            channel->close();
                            return nullptr;
                        }

                        if (info) {
                            set_body_content_type_info(xsink, **ans, *info);
                            info->setKeyValue("response-headers", ans->refSelf(), xsink);
                            QoreValue raw_hdrs = get_response_headers_raw(h);
                            if (raw_hdrs.getType() == NT_HASH) {
                                info->setKeyValue("response-headers-raw",
                                    raw_hdrs.refSelf(), xsink);
                            }
                            setConnMgrResponseUri(info, h, xsink);
                        }

                        if (recv_callback) {
                            ReferenceHolder<QoreListNode> args(
                                new QoreListNode(autoTypeInfo), xsink);
                            ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                            cb_arg->setKeyValue("hdr", http_fields_at_top_level.load(std::memory_order_relaxed)
                                ? ans->hashRefSelf()
                                : remove_http_field_copies(ans->hashRefSelf(), xsink), xsink);
                            cb_arg->setKeyValue("info", copy_info_for_callback(info, xsink), xsink);
                            cb_arg->setKeyValue("send_aborted", send_ended, xsink);
                            if (obj) {
                                cb_arg->setKeyValue("obj", obj->refSelf(), xsink);
                            }
                            args->push(cb_arg.release(), xsink);
                            // Must NOT reassign `rv` here — `h = rv->get<QoreHashNode>()`
                            // above aliases the hash held by rv; operator= on a
                            // ValueHolder discards the current value, freeing the hash
                            // and turning `h` into a dangling pointer.  Use a local
                            // holder so the callback return value is properly cleaned
                            // up without touching the per-iteration channel recv hash.
                            ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                            if (*xsink) {
                                channel->close();
                                return nullptr;
                            }
                        }

                        // a 401 or 407 challenge is not answered: the callback or the input stream has given the
                        // body, so the request cannot be sent again, and the response is the caller's

                        if (!client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                            response_ended = end_unused_response(**channel, conn, h);
                            if (*xsink) {
                                return nullptr;
                            }
                            channel_done = true;
                            break;
                        }

                        // sendAndStream mode: store channel for later reads,
                        // don't drain the body
                        if (streaming) {
                            keep_streaming_channel(**channel);
                            keep_channel_open = true;
                            // the caller owns the rest of this stream now
                            ss_guard.disarm();
                            break;
                        }
                        // the body is decoded as it is received, unless the caller wants it as sent
                        if (!client_snapshot.encoding_passthru) {
                            std::optional<std::string> ce = get_string_header_value(xsink, **ans,
                                "content-encoding");
                            if (*xsink) {
                                xsink->clear();
                            }
                            if (ce && body_decoder.init(*ce, xsink)) {
                                channel->close();
                                return nullptr;
                            }
                        }
                        // Fall through to check for body data in the same
                        // hash — H2/H3 streaming send can dispatch headers +
                        // body in a single channel event (when the response
                        // fits in one frame).
                    }

                    // Check for body data
                    QoreValue body_val = h->getKeyValue("body");
                    if (!body_val.isNullOrNothing()) {
                        if (os) {
                            if (body_decoder.write(os, body_val, xsink)) {
                                channel->close();
                                return nullptr;
                            }
                        } else if (recv_callback) {
                            int rc = body_decoder.active()
                                ? body_decoder.decode(body_val, decoded_sink, xsink)
                                : deliver_data(body_val.refSelf());
                            if (rc) {
                                channel->close();
                                return nullptr;
                            }
                        }
                        // Fall through to end_stream check — H2/H3 streaming
                        // send can dispatch body and end_stream in a single
                        // channel event when the response fits in one frame.
                    }

                    // Check for end_stream — always fire a terminal
                    // recv_callback with an "hdr" key (NOTHING when no
                    // trailers) regardless of chunked vs fixed-length framing
                    // (the conn_mgr streaming-send path delivers body bytes
                    // through recv_callback for both cases, so the end-of-data
                    // signal must be uniform).  Fire only when end_stream is
                    // actually true — H3 streaming events always carry the
                    // key (false on body chunks, true on the final event).
                    QoreValue end_val = h->getKeyValue("end_stream");
                    if (end_val.getAsBool()) {
                        // the rest of a body that is decoded as it is received
                        if (body_decoder.active()) {
                            int rc = 0;
                            if (os) {
                                rc = body_decoder.finish(os, xsink);
                            } else if (recv_callback) {
                                rc = body_decoder.finish(decoded_sink, xsink);
                            }
                            if (rc) {
                                channel->close();
                                return nullptr;
                            }
                        }
                        if (recv_callback) {
                            ReferenceHolder<QoreListNode> args(
                                new QoreListNode(autoTypeInfo), xsink);
                            ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                            // the trailer fields of the response, if any (qore#6811)
                            QoreValue tv = h->getKeyValue("trailers");
                            cb_arg->setKeyValue("hdr", tv.getType() == NT_HASH
                                && !tv.get<const QoreHashNode>()->empty() ? tv.refSelf() : QoreValue(), xsink);
                            cb_arg->setKeyValue("send_aborted", send_ended, xsink);
                            if (obj) {
                                cb_arg->setKeyValue("obj", obj->refSelf(), xsink);
                            }
                            args->push(cb_arg.release(), xsink);
                            // Must NOT reassign `rv` here — `h = rv->get<QoreHashNode>()`
                            // above aliases the hash held by rv; operator= on a
                            // ValueHolder discards the current value, freeing the hash
                            // and turning `h` into a dangling pointer.  Use a local
                            // holder so the callback return value is properly cleaned
                            // up without touching the per-iteration channel recv hash.
                            ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                            if (*xsink) {
                                channel->close();
                                return nullptr;
                            }
                        }
                        break;
                    }
                }

                // Every exit from the drain loop above means the response
                // stream is no longer pending: it ended, the peer closed it,
                // or it was handed to the caller.  Nothing left to abandon,
                // except for a redirect or an authentication challenge that was not read to its end: the next message
                // of a persistent client would find its connection in use (qore#9677).
                // A request whose body was not sent to its end is given up: this side of the stream can still be open
                // (qore#9919).
                if ((!pin || response_ended) && !send_ended) {
                    ss_guard.disarm();
                }

                if (!keep_channel_open) {
                    channel->close();
                }

                if (channel_done && !client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                    // redirect — falls through to redirect block below
                } else {
                    if (!ans) {
                        // the loop above can end with the error of the request (a closed connection, or the
                        // cancellation that closed it) already raised
                        if (!*xsink) {
                            xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                                "no response received from streaming request");
                        }
                        close_and_evict_if_unusable();
                        return nullptr;
                    }
                    break;
                }
            } else {
                // Non-streaming receive: block on future
                QoreValue future_v = submit_result->getKeyValue("future");
                if (future_v.getType() != NT_OBJECT) {
                    xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
                        "submitRequestStreamingSend result missing 'future' key");
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                QoreObject* future_obj = const_cast<QoreObject*>(
                    future_v.get<const QoreObject>());
                future_obj->ref();
                std::shared_ptr<HttpClientRequestPhaseState> req_phase = event_sink
                    ? event_sink->takeRequestPhaseState(future_obj) : nullptr;

                int64_t wait_start_us = event_sink ? q_get_monotonic_us() : 0;
                QoreValue result = q_future_get_http_response(future_obj, timeout_ms, ss_guard.conn, xsink);
                future_obj->deref(xsink);

                if (*xsink) {
                    if (event_sink && QoreStringDataHelper(xsink->getExceptionErr()) == "FUTURE-TIMEOUT") {
                        event_sink->recordTimeoutWarning(q_get_monotonic_us(), wait_start_us, req_phase.get());
                    }
                    // the error of the send says more than a timeout of the wait
                    if (send_ended && QoreStringDataHelper(xsink->getExceptionErr()) == "FUTURE-TIMEOUT") {
                        raise_send_end_error();
                    }
                    // a request whose wait timed out reports the state of its HTTP/2 stream or HTTP/1.x close-delimited
                    // body (qore#7826, qore#10081)
                    qore_http2_append_request_stream_state(xsink, ss_guard.conn, ss_guard.stream_id);
                    qore_http1_append_request_timeout_state(xsink, ss_guard.conn);
                    // the request future's timeout is this client's own "timeout" option expiring; report
                    // the SOCKET-TIMEOUT that the HTTPClient methods document rather than the future's
                    // implementation-level error code
                    q_future_rename_timeout(xsink, "SOCKET-TIMEOUT", "HTTP request timed out");
                    // a cancellation of this thread that ended the request first (the code that it ends closes the
                    // transport) is reported as such
                    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                    result.discard(xsink);
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                if (result.getType() != NT_HASH) {
                    result.discard(xsink);
                    xsink->raiseException("HTTPCLIENT-INTERNAL-ERROR",
                        "Future returned non-hash result type %d",
                        (int)result.getType());
                    close_and_evict_if_unusable();
                    return nullptr;
                }
                // the request completed; nothing left to abandon, unless its body was not sent to its end: this side of
                // the stream can still be open then (qore#9919)
                if (!send_ended) {
                    ss_guard.disarm();
                }

                // Transform to legacy flat format
                ReferenceHolder<QoreHashNode> raw_resp(
                    result.get<QoreHashNode>(), xsink);
                set_response(*raw_resp);
                if (*xsink) {
                    return nullptr;
                }

                code = (int)ans->getKeyValue("status_code").getAsBigInt();

                if (info) {
                    set_body_content_type_info(xsink, **ans, *info);
                    info->setKeyValue("response-headers", ans->refSelf(), xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    QoreValue raw_hdrs = get_response_headers_raw(*raw_resp);
                    if (raw_hdrs.getType() == NT_HASH) {
                        info->setKeyValue("response-headers-raw",
                            raw_hdrs.refSelf(), xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                    }
                    setConnMgrResponseUri(info, *raw_resp, xsink);
                }

                if (!ans->is_unique()) {
                    ans = ans->copy();
                }
            }
        } else if (recv_callback || os) {
            // Streaming receive path: use Channel-based delivery
            QoreChannel* channel_raw = nullptr;
            // stays false for a request on the connection of a persistent client, which is not repeated (qore#9677)
            bool conn_reused = false;
            // true if the request is repeated on a new connection
            bool stream_retry = false;
            HttpClientConnectionBase* stream_conn_raw = nullptr;
            int64_t stream_id = pin
                ? qore_http_manager_ops(mgr).requestStreamingOnce(meth, scheme, this_connection.host.c_str(),
                    this_connection.port, msgpath, *nh, body_ptr, body_len, channel_raw, xsink, event_sink, nullptr,
                    nullptr, &stream_conn_raw, pin->get())
                : mgr.requestStreaming(meth, scheme, this_connection.host.c_str(), this_connection.port,
                    msgpath, *nh, body_ptr, body_len, channel_raw, xsink, event_sink, &conn_reused, &stream_conn_raw);
            ReferenceHolder<HttpClientConnectionBase> stream_conn(stream_conn_raw, xsink);
            // a request that could not be submitted because its reused connection was found closed has been
            // repeated on a new connection by the connection manager, which then reports no reused connection
            if (*xsink || stream_id < 0 || !channel_raw) {
                if (repeat_on_retired_mgr()) {
                    continue;
                }
                return nullptr;
            }
            // ReferenceHolder ensures deref on all exit paths
            ReferenceHolder<QoreChannel> channel(channel_raw, xsink);
            // the request is abandoned if the response is not read to its end: closing the channel stops its
            // delivery to this thread, but the connection would go on receiving the rest of the response, which
            // has no end for a stream such as a server-sent event stream, with no reader
            StreamAbandonGuard abandon_guard(mgr, *stream_conn, stream_id);
            // a 101 response ends the request and HTTP/1.x on the connection (qore#7487)
            const bool channel_kept = false;
            SwitchedConnectionGuard switched_guard(mgr, *stream_conn, *channel, code, channel_kept);
            bool channel_done = false;
            // true if the response was a challenge that is answered with the next request
            bool challenge_answered = false;

            // Channel read loop: process streaming response
            bool got_headers = false;
            // Body accumulation for non-chunked + content-encoding case
            // (matches legacy: read full body, decompress, single callback)
            bool is_chunked_response = false;
            std::string resp_content_encoding;
            // the Content-Type used to decode the body, and the charset of a body delivered in chunks, which is
            // determined from the first chunk
            std::string resp_content_type;
            bool chunk_charset_set = false;
            QoreHttpBodyCharset chunk_charset;
            SimpleRefHolder<BinaryNode> accumulated_body;
            // decodes a body that is delivered as it is received
            StreamedBodyDecoder body_decoder;
            // delivers a chunk of a body that is not accumulated to the receive callback: without a content-encoding
            // or with a decoded content-encoding, a text body is delivered as strings decoded by the rules shared by
            // all HTTP clients; the charset is determined from the first chunk, which is the only one that can start
            // with a BOM
            auto deliver_chunk = [&] (QoreValue chunk) -> int {
                QoreValue cb_data;
                if ((resp_content_encoding.empty() || body_decoder.active()) && chunk.getType() == NT_BINARY) {
                    const BinaryNode* bin = chunk.get<const BinaryNode>();
                    if (!chunk_charset_set) {
                        chunk_charset = qore_get_http_body_charset(
                            resp_content_type.empty() ? nullptr : resp_content_type.c_str(),
                            bin->getPtr(), bin->size(), client_snapshot.assumed_encoding);
                        chunk_charset_set = true;
                    } else {
                        chunk_charset.bom_len = 0;
                    }
                    if (chunk_charset.enc && chunk_charset.bom_len <= bin->size()) {
                        cb_data = qore_http_body_string(chunk_charset, bin->getPtr(), bin->size());
                    } else {
                        cb_data = chunk.refSelf();
                    }
                } else {
                    cb_data = chunk.refSelf();
                }
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                cb_arg->setKeyValue("data", qore_sb_adopted(cb_data), xsink);
                cb_arg->setKeyValue("chunked", true, xsink);
                args->push(cb_arg.release(), xsink);
                ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                return *xsink ? -1 : 0;
            };
            // passes decoded body data to the receive callback
            StreamedBodyDecoder::sink_t decoded_sink = [&] (const char* data, size_t len) -> int {
                SimpleRefHolder<BinaryNode> b(new BinaryNode);
                b->append(data, len);
                return deliver_chunk(*b);
            };
            int64_t ch_start_us = event_sink ? q_get_monotonic_us() : 0;
            while (true) {
                bool timed_out = false;
                bool has_value = false;
                HttpClientProgressWait pw(timeout_ms, channel->getHttpProgress(), *stream_conn);
                ValueHolder rv(channel->recv(timeout_ms, xsink, timed_out, has_value, &pw), xsink);
                if (*xsink) {
                    channel->close();
                    return nullptr;
                }
                if (timed_out) {
                    if (event_sink) {
                        event_sink->recordTimeoutWarning(q_get_monotonic_us(), ch_start_us,
                            channel->getPhaseState());
                    }
                    channel->close();
                    xsink->raiseException("SOCKET-TIMEOUT",
                        "timed out after %dms waiting for streaming response", timeout_ms);
                    return nullptr;
                }
                if (!has_value) {
                    // Channel closed with no more data
                    if (!got_headers) {
                        // a cancellation of this thread that closed the connection is reported as such, and the
                        // request is not repeated
                        if (qore_socket_raise_pending_cancel("HTTP request", xsink)) {
                            break;
                        }
                        // a reused connection closed by the peer while it waited in the pool
                        if (canRepeatOnNewConnection(meth, conn_reused, stream_retried)) {
                            stream_retry = true;
                            break;
                        }
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "connection closed before response received");
                    }
                    break;
                }

                if (rv->getType() != NT_HASH) {
                    continue;
                }
                QoreHashNode* h = rv->get<QoreHashNode>();

                // Check for error
                QoreValue err_val = h->getKeyValue("err");
                if (!err_val.isNullOrNothing()) {
                    channel->close();
                    std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
                    if (err_val.getType() == NT_STRING) {
                        QoreStringValueHelper err(err_val);
                        err_str = err->c_str();
                    }
                    QoreValue desc_val = h->getKeyValue("desc");
                    std::string desc_str = "streaming request failed";
                    if (desc_val.getType() == NT_STRING) {
                        QoreStringValueHelper desc(desc_val);
                        desc_str = desc->c_str();
                    }
                    xsink->raiseExceptionArg(err_str.c_str(), h->getKeyValue("arg").refSelf(), "%s", desc_str.c_str());
                    // a cancellation of this thread that ended the request first is reported as such, and the
                    // request is not repeated
                    if (qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink)) {
                        return nullptr;
                    }
                    // a reused connection closed by the peer before a response was received
                    if (!got_headers && qore_http_manager_ops::isConnectionClosedError(*xsink)
                            && canRepeatOnNewConnection(meth, conn_reused, stream_retried)) {
                        xsink->clear();
                        stream_retry = true;
                        break;
                    }
                    return nullptr;
                }

                // Check for response headers
                QoreValue sc_val = h->getKeyValue("status_code");
                if (!sc_val.isNullOrNothing() && !got_headers) {
                    got_headers = true;
                    // Transform to flat format for redirect/error processing
                    set_response(h);
                    if (*xsink) {
                        channel->close();
                        return nullptr;
                    }
                    code = (int)sc_val.getAsBigInt();

                    // Process content-type (sets _qore_orig_content_type, charset)
                    if (processContentType(xsink, **ans)) {
                        channel->close();
                        return nullptr;
                    }

                    if (info) {
                        set_body_content_type_info(xsink, **ans, *info);
                        info->setKeyValue("response-headers", ans->refSelf(), xsink);
                        QoreValue raw_hdrs = get_response_headers_raw(h);
                        if (raw_hdrs.getType() == NT_HASH) {
                            info->setKeyValue("response-headers-raw", raw_hdrs.refSelf(), xsink);
                        }
                        setConnMgrResponseUri(info, h, xsink);
                    }

                    // Determine response transfer-encoding and content-encoding
                    // for body delivery decisions
                    {
                        // the body is chunked if the final transfer coding is chunked (RFC 9112 section 6.3)
                        if (my_socket_priv::isHttpResponseBodyChunked(ans->getKeyValue("transfer-encoding"))) {
                            is_chunked_response = true;
                        }
                        if (*xsink) {
                            xsink->clear();
                        }
                        std::optional<std::string> ce = get_string_header_value(xsink, **ans,
                            "content-encoding");
                        if (ce && !ce->empty() && qore_ascii_strcasecmp(ce->c_str(), "identity")) {
                            resp_content_encoding = *ce;
                        }
                        if (*xsink) {
                            xsink->clear();
                        }
                        {
                            QoreValue ct = ans->getKeyValue("_qore_orig_content_type");
                            if (ct.getType() != NT_STRING) {
                                ct = ans->getKeyValue("content-type");
                            }
                            resp_content_type = getBodyContentType(**ans, ct);
                        }
                        // For non-chunked, non-event-stream responses with a
                        // recv_callback, accumulate the full body and deliver it
                        // in a single data callback at end_stream.  H3 splits a
                        // multi-datagram response across per-DATA-frame channel
                        // events (one event per ~1200 bytes), so delivering each
                        // event verbatim would violate the H1/H2 contract that
                        // a non-chunked body produces exactly one recv_callback
                        // invocation — consumers like DataStreamClient's
                        // ds_get_recv treat each data callback as a complete
                        // body for non-chunked responses and overwrite earlier
                        // chunks otherwise, leaving only the last datagram's
                        // bytes.  text/event-stream is excluded so SSE retains
                        // per-event delivery.
                        bool is_event_stream = false;
                        {
                            std::optional<std::string> ct = get_string_header_value(xsink,
                                **ans, "content-type", true);
                            if (*xsink) {
                                xsink->clear();
                            }
                            if (ct && qore_ascii_strcasestr(ct->c_str(), "text/event-stream")) {
                                is_event_stream = true;
                            }
                        }
                        if (recv_callback && !os && !is_chunked_response
                                && !is_event_stream) {
                            accumulated_body = new BinaryNode();
                        }
                        // an accumulated body is decoded when it is complete; any other body is decoded as it is
                        // received, unless the caller wants it as sent
                        if (!accumulated_body && !client_snapshot.encoding_passthru
                                && body_decoder.init(resp_content_encoding, xsink)) {
                            channel->close();
                            return nullptr;
                        }
                    }

                    // a 401 or 407 challenge is answered once with the client's credentials, as in the path without a
                    // receive callback; the callback is told that another response follows
                    if (!auth_retried && !client_snapshot.error_passthru
                            && (code == 407 || (code == 401 && chain.canAuthenticate(this_connection)))
                            && tryAuthChallenge(code, **ans, meth, msgpath, this_connection, chain.credential_origin,
                                client_snapshot.proxy, headers, *nh, xsink)) {
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                        auth_retried = challenge_answered = true;
                    }

                    // Invoke recv_callback with header hash (matching
                    // runHeaderCallback format: single hash arg with keys
                    // hdr, info, send_aborted, obj)
                    if (recv_callback) {
                        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                        ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                        cb_arg->setKeyValue("hdr", http_fields_at_top_level.load(std::memory_order_relaxed)
                            ? ans->hashRefSelf()
                            : remove_http_field_copies(ans->hashRefSelf(), xsink), xsink);
                        cb_arg->setKeyValue("info", copy_info_for_callback(info, xsink), xsink);
                        cb_arg->setKeyValue("send_aborted", false, xsink);
                        if (challenge_answered) {
                            cb_arg->setKeyValue("challenge_answered", true, xsink);
                        }
                        if (obj) {
                            cb_arg->setKeyValue("obj", obj->refSelf(), xsink);
                        }
                        args->push(cb_arg.release(), xsink);
                        // See comment on the 3-space-indent sibling site below —
                        // do NOT reassign `rv` (which aliases the per-iteration
                        // channel recv hash referenced by `h`).
                        ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                    }

                    if (challenge_answered) {
                        // the request is sent again; the body of this response is not used
                        if (end_unused_response(**channel, *stream_conn, h)) {
                            abandon_guard.disarm();
                        }
                        if (*xsink) {
                            return nullptr;
                        }
                        break;
                    }

                    // Check for redirect
                    if (!client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                        // Drain and close channel, then reloop
                        if (end_unused_response(**channel, *stream_conn, h)) {
                            abandon_guard.disarm();
                        }
                        if (*xsink) {
                            return nullptr;
                        }
                        channel_done = true;
                        break;  // break out of channel loop; redirect handling below
                    }
                    // Fall through to check for body data in the same hash —
                    // the H2/H3 poll op dispatches headers + body in a single
                    // channel event when the response fits in one frame
                    // (see the sibling streaming-send recv branch above that
                    // already has this fall-through).  Without it, body bytes
                    // are lost whenever DATA arrives in the same batch as
                    // HEADERS, which is the common case for small responses
                    // (e.g. DataStream records over H2).
                }

                // Check for body data
                QoreValue body_val = h->getKeyValue("body");
                if (!body_val.isNullOrNothing()) {
                    if (os) {
                        // Write to OutputStream
                        if (body_decoder.write(os, body_val, xsink)) {
                            channel->close();
                            return nullptr;
                        }
                    } else if (recv_callback) {
                        if (accumulated_body) {
                            // Buffer for decompression at end_stream
                            if (body_val.getType() == NT_BINARY) {
                                const BinaryNode* bin = body_val.get<const BinaryNode>();
                                accumulated_body->append(bin->getPtr(), bin->size());
                            } else if (body_val.getType() == NT_STRING) {
                                QoreStringValueHelper str(body_val);
                                accumulated_body->append(str->c_str(), str->size());
                            }
                            // the buffered body is limited like a body that is returned whole
                            if (client_snapshot.max_response_body_size > 0
                                    && (int64)accumulated_body->size() > client_snapshot.max_response_body_size) {
                                xsink->raiseException("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", "the response body "
                                    "of at least %lld bytes exceeds the maximum response body size of %lld bytes",
                                    (long long)accumulated_body->size(),
                                    (long long)client_snapshot.max_response_body_size);
                                channel->close();
                                return nullptr;
                            }
                        } else {
                            int rc = body_decoder.active()
                                ? body_decoder.decode(body_val, decoded_sink, xsink)
                                : deliver_chunk(body_val);
                            if (rc) {
                                channel->close();
                                return nullptr;
                            }
                        }
                    }
                    // Fall through to end_stream check — H2/H3 deliver body
                    // and end_stream in the same channel event for small
                    // single-frame responses.  Without this, accumulated_body
                    // is never decompressed and the terminal recv_callback
                    // (hdr=NOTHING) never fires, leaving DataStreamClient
                    // with an empty body.
                }

                // Check for end_stream — fire only when actually true.  H3
                // streaming events always carry end_stream (false on body
                // chunks, true on the final event), so guarding on bare
                // presence would prematurely flush partial body and fire
                // the terminal callback on every chunk.
                QoreValue end_val = h->getKeyValue("end_stream");
                if (end_val.getAsBool()) {
                    // the response has been received; nothing is left to abandon
                    abandon_guard.disarm();
                    // For accumulated non-chunked bodies (whether encoded or
                    // not), deliver as a single data callback at end_stream.
                    // When a content-encoding is present, decode first; when
                    // there is none, convert the raw bytes to a UTF-8 string
                    // to mirror the per-chunk callback path's binary→string
                    // conversion (which itself mirrors readHttpChunkedBody).
                    // The matching one-call-per-non-chunked-body contract is
                    // what consumers like DataStreamClient's ds_get_recv rely
                    // on — see the accumulated_body allocation site above.
                    // Skip the data callback when no body bytes accumulated
                    // (e.g. 204 No Content): consumers like DataStreamClient
                    // would otherwise try to deserialize an empty body with
                    // the response's content-type and raise a spurious
                    // DESERIALIZATION-ERROR.  The terminal hdr=NOTHING
                    // callback below still fires to signal end-of-data.
                    // the rest of a body that is decoded as it is received
                    if (body_decoder.active()) {
                        if (os) {
                            if (body_decoder.finish(os, xsink)) {
                                channel->close();
                                return nullptr;
                            }
                        } else if (recv_callback) {
                            if (body_decoder.finish(decoded_sink, xsink)) {
                                channel->close();
                                return nullptr;
                            }
                        }
                    }
                    if (recv_callback && accumulated_body && accumulated_body->size()) {
                        bool ignore_encoding = false;
                        qore_uncompress_to_string_max_t dec =
                            get_decoder_for_content_encoding(
                                resp_content_encoding.c_str(), ignore_encoding);
                        QoreValue cb_data;
                        const char* body_ct = resp_content_type.empty() ? nullptr : resp_content_type.c_str();
                        if (dec && !ignore_encoding) {
                            // decompressed, then decoded by the rules shared by all HTTP clients
                            qore_uncompress_to_binary_max_t bin_dec =
                                get_binary_decoder_for_content_encoding(resp_content_encoding.c_str(), xsink);
                            SimpleRefHolder<BinaryNode> decoded(bin_dec && !*xsink
                                ? bin_dec(*accumulated_body, client_snapshot.max_response_body_size, xsink) : nullptr);
                            if (*xsink) {
                                convert_response_body_limit_error(client_snapshot.max_response_body_size, xsink);
                                channel->close();
                                return nullptr;
                            }
                            cb_data = qore_decode_http_response_body(body_ct,
                                decoded ? *decoded : *accumulated_body, client_snapshot.assumed_encoding, xsink);
                        } else if (resp_content_encoding.empty()) {
                            cb_data = qore_decode_http_response_body(body_ct, *accumulated_body,
                                client_snapshot.assumed_encoding, xsink);
                        } else {
                            // Unknown encoding — pass raw binary
                            cb_data = accumulated_body.release();
                        }
                        // a body that is not valid in its encoding (qore#6554)
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                        ReferenceHolder<QoreListNode> args(
                            new QoreListNode(autoTypeInfo), xsink);
                        ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                        cb_arg->setKeyValue("data", qore_sb_adopted(cb_data), xsink);
                        cb_arg->setKeyValue("chunked", false, xsink);
                        args->push(cb_arg.release(), xsink);
                        // See comment on the 3-space-indent sibling site below —
                        // do NOT reassign `rv` (which aliases the per-iteration
                        // channel recv hash referenced by `h`).
                        ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                    }
                    // Always fire a terminal recv_callback with an "hdr" key
                    // (NOTHING when no trailers) to signal end-of-data.  The
                    // conn_mgr streaming recv path delivers body bytes through
                    // recv_callback for both chunked and fixed-length responses
                    // (see the is_chunked=true data hash above), so the contract
                    // is unified: consumers using h.hasKey("hdr") to detect EOD
                    // (e.g. ds_get_recv) work regardless of framing.
                    if (recv_callback) {
                        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                        ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
                        // the trailer fields of the response, if any (qore#6811)
                        QoreValue tv = h->getKeyValue("trailers");
                        cb_arg->setKeyValue("hdr", tv.getType() == NT_HASH
                            && !tv.get<const QoreHashNode>()->empty() ? tv.refSelf() : QoreValue(), xsink);
                        cb_arg->setKeyValue("send_aborted", false, xsink);
                        if (obj) {
                            cb_arg->setKeyValue("obj", obj->refSelf(), xsink);
                        }
                        args->push(cb_arg.release(), xsink);
                        // See comment on the 3-space-indent sibling site below —
                        // do NOT reassign `rv` (which aliases the per-iteration
                        // channel recv hash referenced by `h`).
                        ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                    }
                    break;
                }
            }

            // Close the channel now that we're done reading
            channel->close();

            // the request is repeated once on a new connection
            if (stream_retry) {
                stream_retried = true;
                continue;
            }

            // the request is sent again with the answer to the challenge
            if (challenge_answered) {
                continue;
            }

            // If we broke out for a redirect, handle it
            if (channel_done && !client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                // redirect handling falls through to the redirect block below
            } else {
                // Non-redirect: streaming is complete, return the headers
                if (!ans) {
                    // the loop above can end with the error of the request (a closed connection, or the
                    // cancellation that closed it) already raised
                    if (!*xsink) {
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "no response received from streaming request");
                    }
                    return nullptr;
                }
                break;
            }
        } else if (streaming) {
            // sendAndStream path: submit as streaming, read only headers,
            // store the channel for later readHTTPChunk/readServerSentEvent
            QoreChannel* channel_raw = nullptr;
            HttpClientConnectionBase* stream_conn_raw = nullptr;
            int64_t stream_id = pin
                ? qore_http_manager_ops(mgr).requestStreamingOnce(meth, scheme, this_connection.host.c_str(),
                    this_connection.port, msgpath, *nh, body_ptr, body_len, channel_raw, xsink, event_sink, nullptr,
                    nullptr, &stream_conn_raw, pin->get())
                : mgr.requestStreaming(meth, scheme, this_connection.host.c_str(), this_connection.port,
                    msgpath, *nh, body_ptr, body_len, channel_raw, xsink, event_sink, nullptr, &stream_conn_raw);
            ReferenceHolder<HttpClientConnectionBase> stream_conn(stream_conn_raw, xsink);
            if (*xsink || stream_id < 0 || !channel_raw) {
                if (repeat_on_retired_mgr()) {
                    continue;
                }
                return nullptr;
            }
            ReferenceHolder<QoreChannel> channel(channel_raw, xsink);
            // the request is abandoned unless its channel is kept for the reads of the body (see the recv_callback
            // path above)
            StreamAbandonGuard abandon_guard(mgr, *stream_conn, stream_id);
            // a 101 response ends the request and HTTP/1.x on the connection (qore#7487); the channel is kept for the
            // reads of the body
            const bool channel_kept = true;
            SwitchedConnectionGuard switched_guard(mgr, *stream_conn, *channel, code, channel_kept);
            bool channel_done = false;
            // true if the response was a challenge that is answered with the next request
            bool challenge_answered = false;

            // Read only headers from the channel — body stays for later reads
            int64_t ch_start_us = event_sink ? q_get_monotonic_us() : 0;
            while (true) {
                bool timed_out = false;
                bool has_value = false;
                HttpClientProgressWait pw(timeout_ms, channel->getHttpProgress(), *stream_conn);
                ValueHolder rv(channel->recv(timeout_ms, xsink, timed_out, has_value, &pw), xsink);
                if (*xsink) {
                    channel->close();
                    return nullptr;
                }
                if (timed_out) {
                    if (event_sink) {
                        event_sink->recordTimeoutWarning(q_get_monotonic_us(), ch_start_us,
                            channel->getPhaseState());
                    }
                    channel->close();
                    xsink->raiseException("SOCKET-TIMEOUT",
                        "timed out after %dms waiting for streaming response headers",
                        timeout_ms);
                    return nullptr;
                }
                if (!has_value) {
                    xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                        "connection closed before response headers received");
                    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                    return nullptr;
                }

                if (rv->getType() != NT_HASH) {
                    continue;
                }
                QoreHashNode* h = rv->get<QoreHashNode>();

                // Check for error
                QoreValue err_val = h->getKeyValue("err");
                if (!err_val.isNullOrNothing()) {
                    channel->close();
                    std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
                    if (err_val.getType() == NT_STRING) {
                        QoreStringValueHelper err(err_val);
                        err_str = err->c_str();
                    }
                    QoreValue desc_val = h->getKeyValue("desc");
                    std::string desc_str = "streaming request failed";
                    if (desc_val.getType() == NT_STRING) {
                        QoreStringValueHelper desc(desc_val);
                        desc_str = desc->c_str();
                    }
                    xsink->raiseExceptionArg(err_str.c_str(), h->getKeyValue("arg").refSelf(), "%s", desc_str.c_str());
                    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                    return nullptr;
                }

                // Check for response headers
                QoreValue sc_val = h->getKeyValue("status_code");
                if (!sc_val.isNullOrNothing()) {
                    set_response(h);
                    if (*xsink) {
                        channel->close();
                        return nullptr;
                    }
                    code = (int)sc_val.getAsBigInt();

                    if (processContentType(xsink, **ans)) {
                        channel->close();
                        return nullptr;
                    }

                    if (info) {
                        set_body_content_type_info(xsink, **ans, *info);
                        info->setKeyValue("response-headers", ans->refSelf(), xsink);
                        QoreValue raw_hdrs = get_response_headers_raw(h);
                        if (raw_hdrs.getType() == NT_HASH) {
                            info->setKeyValue("response-headers-raw",
                                raw_hdrs.refSelf(), xsink);
                        }
                        setConnMgrResponseUri(info, h, xsink);
                    }

                    // a 401 or 407 challenge is answered once with the client's credentials
                    if (!auth_retried && !client_snapshot.error_passthru
                            && (code == 407 || (code == 401 && chain.canAuthenticate(this_connection)))
                            && tryAuthChallenge(code, **ans, meth, msgpath, this_connection, chain.credential_origin,
                                client_snapshot.proxy, headers, *nh, xsink)) {
                        if (*xsink) {
                            channel->close();
                            return nullptr;
                        }
                        auth_retried = challenge_answered = true;
                    }

                    if (challenge_answered) {
                        if (end_unused_response(**channel, *stream_conn, h)) {
                            abandon_guard.disarm();
                        }
                        if (*xsink) {
                            return nullptr;
                        }
                        break;
                    }

                    // Check for redirect
                    if (!client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                        if (end_unused_response(**channel, *stream_conn, h)) {
                            abandon_guard.disarm();
                        }
                        if (*xsink) {
                            return nullptr;
                        }
                        channel_done = true;
                    } else {
                        // Store the channel for later reads via
                        // readHTTPChunk / readServerSentEvent
                        keep_streaming_channel(**channel);
                        // the body is read from the channel later
                        abandon_guard.disarm();
                    }
                    break;
                }
            }

            // the request is sent again with the answer to the challenge
            if (challenge_answered) {
                continue;
            }

            if (channel_done && !client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
                // redirect — falls through to redirect block below
            } else {
                if (!ans) {
                    // the loop above can end with the error of the request (a closed connection, or the
                    // cancellation that closed it) already raised
                    if (!*xsink) {
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "no response received from streaming request");
                    }
                    return nullptr;
                }
                break;
            }
        } else {
            // Non-streaming path: submit and await complete response
            // whether the request reached a stream, so a non-idempotent request (ex: POST) is not replayed on the
            // H1/H2 fallback after a failed opportunistic HTTP/3 upgrade when the peer may have processed it (#7247)
            bool request_submitted = false;
            ReferenceHolder<QoreHashNode> raw_resp(
                pin
                    ? qore_http_manager_ops(mgr).requestOnce(meth, scheme, this_connection.host.c_str(),
                        this_connection.port, msgpath, *nh, body_ptr, body_len, timeout_ms, xsink, event_sink,
                        nullptr, pin->get(), &request_submitted, true)
                    : qore_http_manager_ops(mgr).request(meth, scheme, this_connection.host.c_str(),
                        this_connection.port, msgpath, *nh, body_ptr, body_len, timeout_ms, xsink, event_sink,
                        &request_submitted, true),
                xsink);
            // HttpClientConnectionManagerBase::request() documents FUTURE-TIMEOUT for its own callers, but
            // this class documents SOCKET-TIMEOUT for a request that exceeds its "timeout" option; translate
            // at this boundary so the documented error reaches the caller
            q_future_rename_timeout(xsink, "SOCKET-TIMEOUT", "HTTP request timed out");
            if ((!raw_resp || *xsink) && repeat_on_retired_mgr()) {
                continue;
            }
            if (!raw_resp || *xsink) {
                // A request on an HTTP/3 connection whose peer did not acknowledge it before the connection was
                // closed, or that the server reset with a stateless reset (HTTP3-STATELESS-RESET: it has no state for
                // the connection, qore#6931)
                // (HTTP3-PEER-UNRESPONSIVE: within the connect timeout of the request; or HTTP3-IDLE-CLOSE: by the
                // idle timer) went to a server whose connection state is gone (ex: it restarted).  The server may
                // still have processed it before it went away, so only an idempotent request is repeated, once, on
                // a new connection (RFC 9110 section 9.2.2): the next pass takes the Alt-Svc upgrade again, and
                // falls back to HTTP/1.1 or HTTP/2 if HTTP/3 fails there; another request raises the error, and the
                // next request takes a new connection (qore#6930); not for a cancelled request, which is reported
                if (!pin && http3_active && !attempted_h3_upgrade && !undelivered_h3_retried && *xsink
                        && qore_http_manager_ops::isIdempotentMethod(meth)
                        && !qore_http_manager_ops::isCancelPending()) {
                    QoreStringValueHelper err(xsink->getExceptionErr());
                    if (!strcmp(err->c_str(), "HTTP3-PEER-UNRESPONSIVE")
                            || !strcmp(err->c_str(), "HTTP3-STATELESS-RESET")
                            || !strcmp(err->c_str(), "HTTP3-IDLE-CLOSE")) {
                        undelivered_h3_retried = true;
                        // a request that selects its own target (sendUrl()) is repeated on a new connection of the
                        // client's connection manager, which it leaves as it is (qore#7720); one of the client's own
                        // replaces the manager that it used, unless another thread's request has done so (qore#7741)
                        if (!request_target) {
                            replaceConnMgrIf(mgr_holder, false, client_snapshot.settings_gen);
                        }
                        xsink->clear();
                        continue;
                    }
                }
                // If this was an Alt-Svc-driven H3 upgrade attempt,
                // mark the Alt-Svc entry with a backoff and retry
                // over H1/H2.
                // (not for a cancelled request: the cancellation is reported, and the Alt-Svc entry is kept)
                if (attempted_h3_upgrade
                        && http3_mode != HTTP3_MODE_REQUIRED
                        && !qore_http_manager_ops::isCancelPending()) {
                    markAltSvcFailed(this_connection.host.c_str(),
                        this_connection.port);
                    // the HTTP/3 manager that the upgrade made is replaced and retired, unless another thread's
                    // request has done so (qore#7741); also when the request's manager is its own, made after
                    // setURL() made its copy of the client's settings older (qore#9509).  This retires the HTTP/3
                    // path for later requests (http3_active is cleared) before any error is reported below
                    fallbackFromUpgrade(upgrade_epoch);
                    // a non-idempotent request (ex: POST) that was submitted to a QUIC stream may have been
                    // processed by the server before the upgrade failed: it must not be silently replayed on the
                    // H1/H2 fallback.  Report the first error instead (RFC 9110 section 9.2.2), with the HTTP/3 path
                    // already retired above so later requests use HTTP/1.1 or HTTP/2; a request that was never
                    // submitted is safe to repeat (qore#7247)
                    if (request_submitted && !qore_http_manager_ops::isIdempotentMethod(meth)) {
                        return nullptr;
                    }
                    xsink->clear();
                    continue;
                }
                return nullptr;
            }
            // Surface stream-level errors (e.g., H2 RST_STREAM, H3
            // STREAM-RESET) as a typed exception so callers see the real
            // failure instead of a partial hash with no status line.  When
            // the peer resets the stream before sending HEADERS, the
            // Promise is resolved with an end_stream-only marker hash —
            // the getAsBigInt() coercion below would otherwise produce
            // code==0 and the caller would get a confusing empty hash.
            {
                QoreValue err_val = raw_resp->getKeyValue("err");
                if (!err_val.isNullOrNothing()) {
                    std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
                    if (err_val.getType() == NT_STRING) {
                        QoreStringValueHelper err(err_val);
                        err_str = err->c_str();
                    }
                    QoreValue desc_val = raw_resp->getKeyValue("desc");
                    std::string desc_str = "request failed";
                    if (desc_val.getType() == NT_STRING) {
                        QoreStringValueHelper desc(desc_val);
                        desc_str = desc->c_str();
                    }
                    xsink->raiseExceptionArg(err_str.c_str(), raw_resp->getKeyValue("arg").refSelf(), "%s",
                        desc_str.c_str());
                    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                    return nullptr;
                }
                QoreValue sc_val = raw_resp->getKeyValue("status_code");
                if (sc_val.isNullOrNothing() || sc_val.getAsBigInt() <= 0) {
                    // No status line — the connection/stream ended before
                    // a response header arrived.  For H2 the most likely
                    // cause is a RST_STREAM from the server (e.g., body
                    // size limit); for H1 it's a premature close.
                    QoreValue proto = raw_resp->getKeyValue("protocol");
                    std::string proto_storage;
                    const char* proto_str = "h1";
                    if (proto.getType() == NT_STRING) {
                        QoreStringValueHelper proto_helper(proto);
                        proto_storage = proto_helper->c_str();
                        proto_str = proto_storage.c_str();
                    }
                    if (!strcmp(proto_str, "h2")) {
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "HTTP/2 stream ended before response headers "
                            "received (likely RST_STREAM from peer)");
                    } else if (!strcmp(proto_str, "h3")) {
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "HTTP/3 stream ended before response headers "
                            "received (likely STREAM-RESET from peer)");
                    } else {
                        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                            "connection closed before response headers "
                            "received");
                    }
                    // a cancellation of this thread that ended the request first is reported as such
                    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                    return nullptr;
                }
            }

            // Transform to legacy flat format
            set_response(*raw_resp);
            if (*xsink) {
                return nullptr;
            }

            code = (int)ans->getKeyValue("status_code").getAsBigInt();

            if (info) {
                set_body_content_type_info(xsink, **ans, *info);
                info->setKeyValue("response-headers", ans->refSelf(), xsink);
                if (*xsink) {
                    return nullptr;
                }
                // Populate response-headers-raw with original-case keys
                QoreValue raw_hdrs = get_response_headers_raw(*raw_resp);
                if (raw_hdrs.getType() == NT_HASH) {
                    info->setKeyValue("response-headers-raw", raw_hdrs.refSelf(), xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }
                setConnMgrResponseUri(info, *raw_resp, xsink);
            }

            if (!ans->is_unique()) {
                ans = ans->copy();
            }
        }

        // The response events (@ref QORE_EVENT_HTTP_MESSAGE_RECEIVED and
        // @ref QORE_EVENT_HTTP_CONTENT_LENGTH) are reported by the protocol layer through the event sink
        // of this request, when the response header is received — a client that monitors a response must
        // see them while the body is still being read, which an event reported here could not do.

        // Handle 401/407 auth challenges — retry once with computed credentials; not for a streamed body, which
        // cannot be sent again: the request would be repeated without it
        if (!auth_retried && !stream_body && !client_snapshot.error_passthru
                && (code == 407 || (code == 401 && chain.canAuthenticate(this_connection)))) {
            if (tryAuthChallenge(code, **ans, meth, msgpath, this_connection, chain.credential_origin,
                client_snapshot.proxy, headers, *nh, xsink)) {
                if (*xsink) {
                    return nullptr;
                }
                auth_retried = true;
                continue;
            }
        }

        // Handle redirects (RFC 9110 section 15.4); see is_followed_redirect_status()
        if (!client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
            QoreValue mess_val = ans->getKeyValue("status_message");
            QoreStringNodeValueHelper mess(mess_val);
            const QoreStringNode* mess_node = mess_val.getType() == NT_STRING ? *mess : nullptr;

            SimpleRefHolder<QoreStringNode> loc(get_string_header_node_ref(xsink, **ans, "location"));
            if (*xsink) {
                return nullptr;
            }
            if (loc && !loc->empty()) {
                location_storage = loc->c_str();
                location = location_storage.c_str();
            } else {
                location_storage.clear();
                location = nullptr;
            }
            if (!location) {
                // the reason phrase is the server's text, given valid in the default encoding (qore#9064)
                std::string msg = mess_node ? qore_msg_text(*mess_node) : std::string("<no message>");
                xsink->raiseException("HTTP-CLIENT-REDIRECT-ERROR",
                    "no redirect location given for status code %d: message: '%s'", code, msg.c_str());
                return nullptr;
            }

            if (chain.count >= client_snapshot.max_redirects) {
                break;
            }

            // Fire redirect event on the HTTPClient's event queue
            doRedirectEvent(*loc, mess_node);

            HttpRedirectTarget next;
            if (prepareRedirect(xsink, chain, code, mess_node, *resp_headers, **loc, this_connection, cur_target,
                meth, has_body, !stream_body, next, client_snapshot.prot_map.get(), client_snapshot.default_port)) {
                return nullptr;
            }
            this_connection = next.conn;
            redirect_target = next.target;
            meth = next.method;
            if (next.drop_body) {
                body_ptr = nullptr;
                body_len = 0;
                stream_body = false;
                has_body = false;
            }
            {
                // the previous request may still reference its header hash, so the next request gets a copy
                ReferenceHolder<QoreHashNode> next_headers(nh->copy(), xsink);
                applyRedirectHeaders(chain, next, **next_headers, xsink);
                if (*xsink) {
                    return nullptr;
                }
                nh = next_headers.release();
            }
            host_override = has_header(**nh, "host");
            path_already_encoded = true;
            // the next target may issue its own authentication challenge
            auth_retried = false;

            // Set redirect info in info hash if present
            if (info) {
                QoreString tmp;
                tmp.sprintf("redirect-%d", chain.count);
                info->setKeyValue(tmp.c_str(), loc->refSelf(), xsink);
                if (*xsink) {
                    return nullptr;
                }

                tmp.clear();
                tmp.sprintf("redirect-message-%d", chain.count);
                info->setKeyValue(tmp.c_str(), mess_node ? mess_node->refSelf() : QoreValue(), xsink);
                if (*xsink) {
                    return nullptr;
                }
                info->setKeyValue("redirects", chain.copyHops(), xsink);
                if (*xsink) {
                    return nullptr;
                }
            }

            // send the next request to the resolved target
            mpath = redirect_target.c_str();
            continue;
        }

        break;
    }

    // Check for max redirects exceeded
    if (!client_snapshot.redirect_passthru && is_followed_redirect_status(code)) {
        // the reason phrase is the server's text, given valid in the default encoding (qore#9064)
        SimpleRefHolder<QoreStringNode> mess(get_string_header_node_ref(xsink, **ans, "status_message"));
        std::string msg = mess && !mess->empty() ? qore_msg_text(**mess) : std::string("<no message>");
        if (!location) {
            location = "<no location>";
        }
        // the location is given with any password and query values masked (qore#8912, qore#9001), and not at all if
        // the parser refuses it (qore#8959)
        xsink->raiseException("HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED",
            "maximum redirections (%d) exceeded; redirect code %d to '%s' ignored (message: '%s')",
            client_snapshot.max_redirects, code, mask_url_query_values(q_url_message_text(location)).c_str(),
            msg.c_str());
        return nullptr;
    }

    // the protocol of the response: the client's own state for its own target; a request that selects its own target
    // (sendUrl()) changes nothing on the client, and its protocol is only reported by getHttpVersion() (qore#7720)
    if (response_protocol->getType() == NT_STRING) {
        // the protocol can be an inline short string, which has no node (issue #7038)
        QoreStringDataHelper protocol_str(*response_protocol);
        const char* protocol = protocol_str.c_str();
        if (!request_target) {
            // only from the client's current manager: a request that completes on a manager that another thread's
            // request replaced and retired does not undo the change (qore#7741)
            // the response of a request of the client's own: getHttpVersion() reports the client's state
            last_url_protocol = 0;
            std::lock_guard<std::mutex> lk(conn_mgr_lock);
            if (conn_mgr == last_mgr) {
                http2_active = !strcmp(protocol, "h2");
                http3_active = !strcmp(protocol, "h3");
            }
        } else {
            last_url_protocol = !strcmp(protocol, "h3") ? 3 : (!strcmp(protocol, "h2") ? 2 : 1);
        }
    }

    // Parse Alt-Svc for future HTTP/3 upgrades.  Without this, the conn_mgr
    // dispatch path never populates the alt_svc_cache and subsequent requests
    // do not auto-upgrade to HTTP/3, even when the server advertises h3
    // support.
    if (!request_target && http3_mode != HTTP3_MODE_DISABLED) {
        QoreValue alt_svc_val = ans->getKeyValue("alt-svc");
        if (alt_svc_val.getType() == NT_STRING) {
            QoreStringValueHelper alt_svc(alt_svc_val);
            parseAltSvc(alt_svc->c_str(),
                this_connection.host.c_str(), this_connection.port);
        }
    }

    // Process content-type (skip for streaming paths — recv_callback, os,
    // AND sendAndStream's `streaming` flag all have their content-type
    // processing done inside the channel bridge loop above.  Calling it
    // again here would trip the reference_count()==1 assertion in
    // setKeyValue("_qore_orig_content_type", ...) because the channel
    // bridge already refSelf'd `ans` into the info hash.
    if (!recv_callback && !os && !streaming) {
        if (processContentType(xsink, **ans)) {
            return nullptr;
        }
    }

    // Handle body content-encoding (skip for streaming — body already delivered)
    QoreValue body_val = (!recv_callback && !os && !streaming)
        ? ans->getKeyValue("body") : QoreValue();
    if (!body_val.isNullOrNothing() && body_val.getType() == NT_BINARY) {
        const BinaryNode* bin = body_val.get<const BinaryNode>();
        if (bin && bin->size()) {
            qore_uncompress_to_string_max_t dec = nullptr;
            const char* content_encoding = normalizeContentEncoding(xsink, **ans, false, dec);
            if (*xsink) {
                return nullptr;
            }

            // the body is decoded by the rules shared by all HTTP clients; processContentType() saved the value it
            // read before it stripped any charset parameter
            QoreValue ct = ans->getKeyValue("_qore_orig_content_type");
            if (ct.getType() != NT_STRING) {
                ct = ans->getKeyValue("content-type");
            }
            std::string content_type = getBodyContentType(**ans, ct);
            QoreValue processed = process_binary_body(bin, content_type.empty() ? nullptr : content_type.c_str(),
                client_snapshot.assumed_encoding, content_encoding, client_snapshot.encoding_passthru,
                client_snapshot.max_response_body_size, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (processed) {
                ans->setKeyValue("body", processed.getInternalNode(), xsink);
            }
        }
    }

    // an I/O thread has received the body
    qore_sb_adopted(ans->getKeyValue("body"));

    // Populate info hash with response body
    if (info) {
        QoreValue bv = ans->getKeyValue("body");
        if (!bv.isNullOrNothing()) {
            info->setKeyValue("response-body", bv.refSelf(), xsink);
        }
    }

    // Check error status codes — match the legacy send_internal behavior of
    // NOT raising when a recv_callback or OutputStream was used.  The
    // callback-driven consumer (e.g. DataStreamClient) needs to see the
    // error body through its own decoder and throw a protocol-specific
    // exception (DATASTREAM-CLIENT-RECEIVE-ERROR, SEND-ABORTED, etc.)
    // instead of the generic HTTP-CLIENT-RECEIVE-ERROR.  See the sibling
    // guard at the bottom of the legacy send_internal.
    if (!client_snapshot.error_passthru && !recv_callback && !os && !*xsink
            && (code < 100 || code >= 300)) {
        // the reason phrase is the server's text, given valid in the default encoding (qore#9064)
        SimpleRefHolder<QoreStringNode> mess(get_string_header_node_ref(xsink, **ans, "status_message"));
        std::string msg = mess && !mess->empty() ? qore_msg_text(**mess) : std::string("<no message>");
        assert(!*xsink);
        // the response is given as the caller gets one, without the fields at its top level if the option is off
        // (qore#6811)
        if (stream_rest.body || stream_rest.trailers) {
            // the error gives what was received of a streamed response; info can hold a reference to the response hash
            ReferenceHolder<QoreHashNode> full(ans->copy(), xsink);
            if (stream_rest.body) {
                full->setKeyValue("body", stream_rest.refBody(), xsink);
            }
            if (stream_rest.trailers) {
                full->setKeyValue("trailers", stream_rest.refTrailers(), xsink);
            }
            ans = full.release();
        }
        QoreHashNode* arg = http_fields_at_top_level.load(std::memory_order_relaxed) ? ans.release()
            : remove_http_field_copies(ans.release(), xsink);
        // the headers can hold a URL with credentials, also in a header that is not a URL header (qore#9392)
        arg = mask_response_arg(arg, xsink);
        xsink->raiseExceptionArg("HTTP-CLIENT-RECEIVE-ERROR", arg,
            "HTTP status code %d received: message: %s", code, mask_status_message(msg).c_str());
        return nullptr;
    }

    return *xsink || recv_callback || os ? nullptr : ans.release();
}

QoreHashNode* qore_httpclient_priv::send_websocket_upgrade_conn_mgr(ExceptionSink* xsink, const char* mname,
        const char* meth, const char* mpath, const QoreHashNode* headers, const QoreStringNode* msg_body,
        const void* data, unsigned size, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj,
        const HttpRequestTarget* request_target, int pre_encoded_override) {
    // one consistent copy of the client's URL for the whole request (qore#9291)
    ClientUrlSnapshot client_snapshot = request_target ? request_target->client_snapshot
        : snapshotClientUrl();
    con_info this_connection = client_snapshot.conn;
#ifdef DEBUG
    if (!request_target) {
        debugSetUrlAfterSnapshot();
    }
#endif
    if (!timeout_ms) {
        timeout_ms = client_snapshot.timeout;
    }
    // a request that selected its own URL is upgraded on the target it names, with the same origin rules
    bool cross_origin = false;
    if (request_target) {
        this_connection = request_target->conn;
        mpath = request_target->target.c_str();
        // against the copy of the client's URL that the target was resolved against (qore#9281)
        cross_origin = !is_same_origin(request_target->client_snapshot.conn, this_connection);
    }
    if (!this_connection.has_url()) {
        xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR",
            "no URL set - cannot make WebSocket Upgrade request");
        return nullptr;
    }
    // the upgrade is made on a connection of its own (qore#9677)
    if (client_snapshot.pin) {
        if (client_snapshot.pin->isDead()) {
            qore_http_manager_ops::raisePinnedClosed(xsink);
        } else {
            raisePinnedOther(xsink, "a WebSocket Upgrade request");
        }
        return nullptr;
    }

    http_sensitive_header_set_t effective_sensitive_headers = copySensitiveHeaders();
    bool keep_alive = true;
    bool host_override = false;
    ReferenceHolder<QoreHashNode> nh(getRequestHeaders(xsink, headers,
        msg_body ? msg_body->getEncoding() : nullptr, (data && size), false,
        keep_alive, host_override, cross_origin, effective_sensitive_headers.get(), &client_snapshot.conn,
        client_snapshot.proxy.has_url(), client_snapshot.default_headers.get(), client_snapshot.effective_enc), xsink);
    if (*xsink) {
        return nullptr;
    }

    const void* body_ptr = nullptr;
    size_t body_len = 0;
    if (msg_body && msg_body->size()) {
        body_ptr = msg_body->c_str();
        body_len = msg_body->size();
    } else if (data && size) {
        body_ptr = data;
        body_len = size;
    }

    QoreString pathstr(client_snapshot.enc ? client_snapshot.enc : QCS_UTF8);
    const bool effective_pre_encoded = pre_encoded_override >= 0
        ? (pre_encoded_override != 0)
        : client_snapshot.pre_encoded_urls;
    const char* msgpath = getMsgPath(xsink, this_connection, mpath, pathstr, request_target != nullptr,
        &client_snapshot.default_path, effective_pre_encoded);
    if (*xsink) {
        return nullptr;
    }

    if (info) {
        std::string target_buf;
        info->setKeyValue("request-uri", new QoreStringNodeMaker("%s %s HTTP/%s", meth,
            get_reported_request_target(meth, msgpath, target_buf), client_snapshot.http11 ? "1.1" : "1.0"), xsink);
        if (*xsink) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> info_headers(nh->copy(), xsink);
        if (!host_override) {
            info_headers->setKeyValue("Host",
                getHostHeaderValueUnlocked(this_connection), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        info->setKeyValue("headers", info_headers.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    HttpClientConnectionManagerBase::Options opts;
    opts.protocol = HttpClientProtocol::H1;
    opts.connect_timeout_ms = client_snapshot.connect_timeout_ms;
    opts.request_timeout_ms = client_snapshot.timeout;
    opts.idle_timeout_ms = 60000;
    opts.max_response_body_size = client_snapshot.max_response_body_size;
    opts.ssl_verify_mode = client_snapshot.ssl_verify_mode;
    opts.accept_all_certs = client_snapshot.accept_all_certs;
    opts.ssl_ca_file = client_snapshot.ssl_ca_file;
    opts.ssl_ca_path = client_snapshot.ssl_ca_path;
    opts.ssl_trust_store = client_snapshot.ssl_trust_store.get();
    // the certificate pinned for the server, if any (qore#8723)
    opts.ssl_pinned_cert_der = client_snapshot.ssl_pinned_cert_der;
    opts.client_cert = client_snapshot.client_cert.get();
    opts.client_key = client_snapshot.client_key.get();
    // the proxy of the request's copy, never the client's current one (qore#9509)
    opts.proxy_url = getConnMgrProxyUrl(client_snapshot.proxy);
#ifdef DEBUG
    debugSetProxyUrlAt(QoreHttpClientDrainDebug::PROXY_POINT_CONN_MGR);
#endif
    opts.proxy_authorization = getConnMgrProxyAuthorization(client_snapshot.proxy);
    // a request that selects another origin than the client's is made without the TLS settings bound to the client's
    // origin, as a redirect to another origin is (see qore_httpclient_priv::getCrossOriginConnMgr(); qore#9281)
    if (cross_origin && tls_options_bound_to_origin(opts, (bool)owned_origin)) {
        set_cross_origin_tls_options(opts, (bool)owned_origin);
    }

    HttpClientConnectionManagerBase mgr(opts, xsink);
    if (*xsink) {
        return nullptr;
    }

    const char* scheme = this_connection.ssl ? "https" : "http";
    HttpClientConnectionBase* conn = qore_http_manager_ops(mgr).acquireConnectionRefForSink(scheme,
        this_connection.host.c_str(), this_connection.port, false, event_sink, xsink);
    if (!conn || *xsink) {
        return nullptr;
    }
    ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
    // the stream reservation of the acquire is released once, by this code (qore#7309)
    HttpStreamReservation reservation(conn);

    conn->waitForReadyOrError(timeout_ms, xsink);
    if (*xsink || conn->isClosed()) {
        if (!*xsink) {
            xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR",
                "connection closed before WebSocket Upgrade request");
        }
        mgr.closeAndEvict(conn, xsink);
        return nullptr;
    }

    Http1ClientConnection* h1 = dynamic_cast<Http1ClientConnection*>(conn);
    if (!h1) {
        mgr.closeAndEvict(conn, xsink);
        xsink->raiseException("HTTP-CLIENT-UPGRADE-ERROR",
            "WebSocket Upgrade requires an HTTP/1.1 connection");
        return nullptr;
    }

    if (event_sink->active()) {
        QoreString req_line;
        std::string target_buf;
        req_line.sprintf("%s %s HTTP/%s", meth, get_reported_request_target(meth, msgpath, target_buf),
            client_snapshot.http11 ? "1.1" : "1.0");
        event_sink->sendMessage(req_line, *nh);
    }

    QoreChannel* channel_raw = nullptr;
    int64_t stream_id = conn->submitRequestStreaming(meth, msgpath, *nh,
        body_ptr, body_len, channel_raw, xsink, event_sink);
    reservation.release();
    if (*xsink || stream_id < 0) {
        return nullptr;
    }
    ReferenceHolder<QoreChannel> channel(channel_raw, xsink);

    ReferenceHolder<QoreHashNode> ans(xsink);
    int code = 0;
    bool got_headers = false;
    bool got_end_stream = false;
    bool is_chunked_response = false;
    std::string resp_content_encoding;
    std::string resp_content_type;
    bool chunk_charset_set = false;
    QoreHttpBodyCharset chunk_charset;
    SimpleRefHolder<BinaryNode> accumulated_body;
    StreamedBodyDecoder body_decoder;
    ReferenceHolder<QoreHashNode> resp_trailers(xsink);

    auto deliver_chunk = [&] (QoreValue chunk) -> int {
        QoreValue cb_data;
        if ((resp_content_encoding.empty() || body_decoder.active()) && chunk.getType() == NT_BINARY) {
            const BinaryNode* bin = chunk.get<const BinaryNode>();
            if (!chunk_charset_set) {
                chunk_charset = qore_get_http_body_charset(
                    resp_content_type.empty() ? nullptr : resp_content_type.c_str(),
                    bin->getPtr(), bin->size(), getAssumedHttpEncoding());
                chunk_charset_set = true;
            } else {
                chunk_charset.bom_len = 0;
            }
            if (chunk_charset.enc && chunk_charset.bom_len <= bin->size()) {
                cb_data = new QoreStringNode(
                    static_cast<const char*>(bin->getPtr()) + chunk_charset.bom_len,
                    bin->size() - chunk_charset.bom_len, chunk_charset.enc);
            } else {
                cb_data = chunk.refSelf();
            }
        } else {
            cb_data = chunk.refSelf();
        }
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
        cb_arg->setKeyValue("data", qore_sb_adopted(cb_data), xsink);
        cb_arg->setKeyValue("chunked", true, xsink);
        args->push(cb_arg.release(), xsink);
        ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
        return *xsink ? -1 : 0;
    };
    StreamedBodyDecoder::sink_t decoded_sink = [&] (const char* buf, size_t len) -> int {
        SimpleRefHolder<BinaryNode> bin(new BinaryNode());
        bin->append(buf, len);
        return deliver_chunk(*bin);
    };
    auto finish_recv_callback_non101 = [&] (QoreValue trailers_val) -> int {
        if (body_decoder.active()) {
            if (body_decoder.finish(decoded_sink, xsink)) {
                return -1;
            }
        }
        if (accumulated_body && accumulated_body->size()) {
            bool ignore_encoding = false;
            qore_uncompress_to_string_max_t dec =
                get_decoder_for_content_encoding(resp_content_encoding.c_str(), ignore_encoding);
            QoreValue cb_data;
            const char* body_ct = resp_content_type.empty() ? nullptr : resp_content_type.c_str();
            if (dec && !ignore_encoding) {
                qore_uncompress_to_binary_max_t bin_dec =
                    get_binary_decoder_for_content_encoding(resp_content_encoding.c_str(), xsink);
                SimpleRefHolder<BinaryNode> decoded(bin_dec && !*xsink
                    ? bin_dec(*accumulated_body, client_snapshot.max_response_body_size, xsink) : nullptr);
                if (*xsink) {
                    convert_response_body_limit_error(client_snapshot.max_response_body_size, xsink);
                    return -1;
                }
                cb_data = qore_decode_http_response_body(body_ct,
                    decoded ? *decoded : *accumulated_body, getAssumedHttpEncoding(), xsink);
            } else if (resp_content_encoding.empty()) {
                cb_data = qore_decode_http_response_body(body_ct, *accumulated_body,
                    getAssumedHttpEncoding(), xsink);
            } else {
                cb_data = accumulated_body.release();
            }
            if (*xsink) {
                return -1;
            }
            ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
            ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
            cb_arg->setKeyValue("data", qore_sb_adopted(cb_data), xsink);
            cb_arg->setKeyValue("chunked", false, xsink);
            args->push(cb_arg.release(), xsink);
            ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
            if (*xsink) {
                return -1;
            }
        }
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        ReferenceHolder<QoreHashNode> cb_arg(new QoreHashNode(autoTypeInfo), xsink);
        cb_arg->setKeyValue("hdr", trailers_val.getType() == NT_HASH
            && !trailers_val.get<const QoreHashNode>()->empty() ? trailers_val.refSelf() : QoreValue(), xsink);
        cb_arg->setKeyValue("send_aborted", false, xsink);
        if (obj) {
            cb_arg->setKeyValue("obj", obj->refSelf(), xsink);
        }
        args->push(cb_arg.release(), xsink);
        ValueHolder cb_rv(recv_callback->invoke(*args, xsink), xsink);
        return *xsink ? -1 : 0;
    };

    int64_t ch_start_us = q_get_monotonic_us();
    int64_t deadline_us = timeout_ms > 0 ? ch_start_us + static_cast<int64_t>(timeout_ms) * 1000 : 0;
    while (true) {
        int recv_timeout_ms = timeout_ms;
        if (deadline_us > 0) {
            int64_t remaining_us = deadline_us - q_get_monotonic_us();
            if (remaining_us <= 0) {
                if (event_sink) {
                    event_sink->recordTimeoutWarning(q_get_monotonic_us(), ch_start_us,
                        channel->getPhaseState());
                }
                channel->close();
                xsink->raiseException("SOCKET-TIMEOUT",
                    "timed out after %dms waiting for WebSocket Upgrade response", timeout_ms);
                return nullptr;
            }
            recv_timeout_ms = static_cast<int>((remaining_us + 999) / 1000);
        }
        bool timed_out = false;
        bool has_value = false;
        ValueHolder rv(channel->recv(recv_timeout_ms, xsink, timed_out, has_value), xsink);
        if (*xsink) {
            channel->close();
            return nullptr;
        }
        if (timed_out) {
            if (event_sink) {
                event_sink->recordTimeoutWarning(q_get_monotonic_us(), ch_start_us,
                    channel->getPhaseState());
            }
            channel->close();
            xsink->raiseException("SOCKET-TIMEOUT",
                "timed out after %dms waiting for WebSocket Upgrade response", timeout_ms);
            return nullptr;
        }
        if (!has_value) {
            if (!got_headers) {
                xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
                    "connection closed before WebSocket Upgrade response received");
                qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
                return nullptr;
            }
            break;
        }
        if (rv->getType() != NT_HASH) {
            continue;
        }

        QoreHashNode* h = rv->get<QoreHashNode>();
        QoreValue err_val = h->getKeyValue("err");
        if (!err_val.isNullOrNothing()) {
            channel->close();
            // note: these values can be held in inline short string storage, which has no
            // QoreStringNode; the helpers must stay in scope while the char pointers are used
            QoreStringDataHelper err_data(err_val);
            QoreStringDataHelper desc_data(h->getKeyValue("desc"));
            const char* err_str = err_data ? err_data.c_str() : "HTTP-CLIENT-RECEIVE-ERROR";
            const char* desc_str = desc_data ? desc_data.c_str() : "WebSocket Upgrade request failed";
            // the description is text, not a format
            xsink->raiseExceptionArg(err_str, h->getKeyValue("arg").refSelf(), "%s", desc_str);
            qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
            return nullptr;
        }

        QoreValue sc_val = h->getKeyValue("status_code");
        if (!got_headers && !sc_val.isNullOrNothing()) {
            ans = transformConnMgrResponse(h, xsink);
            if (*xsink) {
                channel->close();
                return nullptr;
            }
            code = static_cast<int>(sc_val.getAsBigInt());
            got_headers = true;

            if (code != 101) {
                if (processContentType(xsink, **ans)) {
                    channel->close();
                    return nullptr;
                }
            }

            if (info) {
                set_body_content_type_info(xsink, **ans, *info);
                if (*xsink) {
                    channel->close();
                    return nullptr;
                }
                // Copy for non-101 so ans stays unique when setting "body" / "trailers" below (qore#9858)
                info->setKeyValue("response-headers", code == 101 ? ans->refSelf() : ans->copy(), xsink);
                if (*xsink) {
                    channel->close();
                    return nullptr;
                }
                QoreValue raw_hdrs = h->getKeyValue("headers_raw");
                if (raw_hdrs.getType() == NT_HASH) {
                    info->setKeyValue("response-headers-raw", raw_hdrs.refSelf(), xsink);
                    if (*xsink) {
                        channel->close();
                        return nullptr;
                    }
                }
                setConnMgrResponseUri(info, h, xsink);
                if (*xsink) {
                    channel->close();
                    return nullptr;
                }
            }

            // Status 101 switches protocols immediately: no HTTP body follows.
            // Any other status is a normal HTTP response whose body must be read to end_stream (RFC 9110 §7.8,
            // qore#9858).
            if (code == 101) {
                break;
            }

            {
                std::optional<std::string> te = get_string_header_value(xsink, **ans, "transfer-encoding", true);
                if (te && qore_ascii_strcasestr(te->c_str(), "chunked")) {
                    is_chunked_response = true;
                }
                if (*xsink) {
                    xsink->clear();
                }
                std::optional<std::string> ce = get_string_header_value(xsink, **ans, "content-encoding");
                if (ce && !ce->empty() && qore_ascii_strcasecmp(ce->c_str(), "identity")) {
                    resp_content_encoding = *ce;
                }
                if (*xsink) {
                    xsink->clear();
                }
                QoreValue ct = ans->getKeyValue("_qore_orig_content_type");
                if (ct.getType() != NT_STRING) {
                    ct = ans->getKeyValue("content-type");
                }
                resp_content_type = getBodyContentType(**ans, ct);
                bool is_event_stream = false;
                std::optional<std::string> ct_str = get_string_header_value(xsink, **ans, "content-type", true);
                if (*xsink) {
                    xsink->clear();
                }
                if (ct_str && qore_ascii_strcasestr(ct_str->c_str(), "text/event-stream")) {
                    is_event_stream = true;
                }
                if (!recv_callback || (!is_chunked_response && !is_event_stream)) {
                    accumulated_body = new BinaryNode();
                }
                if (recv_callback && !accumulated_body && !client_snapshot.encoding_passthru
                        && body_decoder.init(resp_content_encoding, xsink)) {
                    channel->close();
                    return nullptr;
                }
            }

            if (recv_callback) {
                ReferenceHolder<QoreHashNode> cb_hdr(http_fields_at_top_level.load(std::memory_order_relaxed)
                    ? ans->hashRefSelf() : remove_http_field_copies(ans->hashRefSelf(), xsink), xsink);
                if (msock->socket->priv->runHeaderCallback(xsink, "HTTPClient", mname,
                        *recv_callback, nullptr, *cb_hdr, copy_info_for_callback(info, xsink), false, obj)) {
                    channel->close();
                    return nullptr;
                }
            }
            // Fall through: headers, body, and end_stream may arrive in the same channel event.
        }

        if (!got_headers) {
            continue;
        }

        QoreValue body_val = h->getKeyValue("body");
        if (!body_val.isNullOrNothing()) {
            if (accumulated_body) {
                if (body_val.getType() == NT_BINARY) {
                    const BinaryNode* bin = body_val.get<const BinaryNode>();
                    accumulated_body->append(bin->getPtr(), bin->size());
                } else if (body_val.getType() == NT_STRING) {
                    QoreStringValueHelper str(body_val);
                    accumulated_body->append(str->c_str(), str->size());
                }
                if (client_snapshot.max_response_body_size > 0
                        && static_cast<int64>(accumulated_body->size()) > client_snapshot.max_response_body_size) {
                    xsink->raiseException("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", "the response body "
                        "of at least %lld bytes exceeds the maximum response body size of %lld bytes",
                        static_cast<long long>(accumulated_body->size()),
                        static_cast<long long>(client_snapshot.max_response_body_size));
                    channel->close();
                    return nullptr;
                }
            } else if (recv_callback) {
                int rc = body_decoder.active()
                    ? body_decoder.decode(body_val, decoded_sink, xsink)
                    : deliver_chunk(body_val);
                if (rc) {
                    channel->close();
                    return nullptr;
                }
            }
        }

        QoreValue end_val = h->getKeyValue("end_stream");
        if (end_val.getAsBool()) {
            got_end_stream = true;
            QoreValue tv = h->getKeyValue("trailers");
            if (recv_callback) {
                if (finish_recv_callback_non101(tv)) {
                    channel->close();
                    return nullptr;
                }
            } else if (tv.getType() == NT_HASH && !tv.get<const QoreHashNode>()->empty()) {
                resp_trailers = tv.get<const QoreHashNode>()->hashRefSelf();
            }
            break;
        }
    }

    channel->close();

    if (!ans) {
        xsink->raiseException("HTTP-CLIENT-RECEIVE-ERROR",
            "no WebSocket Upgrade response received");
        return nullptr;
    }

    if (code == 101) {
        if (adoptH1SocketIntoMsock(h1, true, xsink)) {
            return nullptr;
        }
        if (recv_callback) {
            // the header given to the callback, without the fields at its top level if the option is off (qore#6811)
            ReferenceHolder<QoreHashNode> cb_hdr(http_fields_at_top_level.load(std::memory_order_relaxed)
                ? ans->hashRefSelf() : remove_http_field_copies(ans->hashRefSelf(), xsink), xsink);
            if (msock->socket->priv->runHeaderCallback(xsink, "HTTPClient", mname,
                    *recv_callback, nullptr, *cb_hdr, copy_info_for_callback(info, xsink), false, obj)) {
                return nullptr;
            }
            return nullptr;
        }
        last_url_protocol = request_target ? 1 : 0;
        return ans.release();
    }

    if (recv_callback) {
        if (!got_end_stream) {
            if (finish_recv_callback_non101(QoreValue())) {
                return nullptr;
            }
        }
        last_url_protocol = request_target ? 1 : 0;
        return nullptr;
    }

    if (accumulated_body && accumulated_body->size()) {
        qore_uncompress_to_string_max_t dec = nullptr;
        const char* content_encoding = normalizeContentEncoding(xsink, **ans, false, dec);
        if (*xsink) {
            return nullptr;
        }
        QoreValue ct = ans->getKeyValue("_qore_orig_content_type");
        if (ct.getType() != NT_STRING) {
            ct = ans->getKeyValue("content-type");
        }
        std::string content_type = getBodyContentType(**ans, ct);
        QoreValue processed = process_binary_body(*accumulated_body,
            content_type.empty() ? nullptr : content_type.c_str(),
            getAssumedHttpEncoding(), content_encoding, client_snapshot.encoding_passthru,
            client_snapshot.max_response_body_size, xsink);
        if (*xsink) {
            return nullptr;
        }
        QoreValue body_node = processed ? processed : QoreValue(accumulated_body.release());
        ans->setKeyValue("body", body_node, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (info) {
            QoreValue bv = ans->getKeyValue("body");
            if (!bv.isNullOrNothing()) {
                info->setKeyValue("response-body", bv.refSelf(), xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
        }
    }

    if (resp_trailers) {
        ans->setKeyValue("trailers", resp_trailers.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    if (!client_snapshot.error_passthru && !*xsink && (code < 100 || code >= 300)) {
        // the reason phrase is the server's text, given valid in the default encoding (qore#9064)
        SimpleRefHolder<QoreStringNode> mess(get_string_header_node_ref(xsink, **ans, "status_message"));
        std::string msg = mess && !mess->empty() ? qore_msg_text(**mess) : std::string("<no message>");
        assert(!*xsink);
        // the response is given as the caller gets one, without the fields at its top level if the option is off
        // (qore#6811)
        QoreHashNode* arg = http_fields_at_top_level.load(std::memory_order_relaxed) ? ans.release()
            : remove_http_field_copies(ans.release(), xsink);
        // the headers can hold a URL with credentials, also in a header that is not a URL header (qore#9392)
        arg = mask_response_arg(arg, xsink);
        xsink->raiseExceptionArg("HTTP-CLIENT-RECEIVE-ERROR", arg,
            "HTTP status code %d received: message: %s", code, mask_status_message(msg).c_str());
        return nullptr;
    }

    // the upgrade request is sent with HTTP/1.1: getHttpVersion() reports the client's own state after a request of
    // its own, and the protocol of a request that selected its own target (qore#7720)
    last_url_protocol = request_target ? 1 : 0;
    return ans.release();
}

QoreHashNode* qore_httpclient_priv::send_internal(ExceptionSink* xsink, const char* mname, const char* meth,
        const char* mpath, const QoreHashNode* headers, const QoreStringNode* msg_body, const void* data,
        unsigned size, const ResolvedCallReferenceNode* send_callback, bool getbody, QoreHashNode* info,
        int timeout_ms, const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream* os,
        InputStream* is, size_t max_chunk_size, const ResolvedCallReferenceNode* trailer_callback, bool streaming,
        const HttpRequestTarget* request_target, int pre_encoded_override) {
    assert(!(data && send_callback));
    assert(!(data && is));
    assert(!(is && send_callback));
    assert(!info || info->is_unique());
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", mname, xsink);
    if (*xsink) {
        return nullptr;
    }

    // issue #4841: the connection path is not overridden when sending

    bool bodyp = false;
    meth = checkMethod(xsink, meth, bodyp);
    if (*xsink) {
        return nullptr;
    }

    // H2C_UPGRADE is deprecated by RFC 9113 §3.2 and was never implemented;
    // raise the deprecated-mode error up front so the rejection does not
    // depend on which code path would have handled the request.
    {
        int gm = qore_global_http2_mode.load(std::memory_order_relaxed);
        bool ld = qore_check_option(QLO_DISABLE_HTTP2);
        if (gm != HTTP2_MODE_DISABLED && !ld
                && http2_mode == HTTP2_MODE_H2C_UPGRADE) {
            xsink->raiseException("HTTP2-ERROR", "h2c-upgrade mode is not supported "
                "(deprecated by RFC 9113); use h2c (h2c-direct) mode for HTTP/2 cleartext "
                "with prior knowledge");
            return nullptr;
        }
    }
    // Delegate to conn_mgr.  HTTP/1 WebSocket Upgrade is also routed
    // through an H1 conn_mgr connection; after the 101 response, the
    // switched socket is extracted from the H1 connection and adopted by
    // this HTTPClient's inherited Socket state for raw WebSocket frames.
    {
        bool is_ws_upgrade = false;
        if (headers) {
            // HTTP headers are case-insensitive - scan the hash looking for
            // "Connection: upgrade" + "Upgrade: websocket" irrespective of
            // the caller's header-key case.
            // the values are comma-separated token lists (RFC 9110 sections 7.6.1 and 7.8), given as a string, as
            // a list of values sent as repeated headers, or as another value sent as a string
            bool has_conn_upgrade = false;
            bool has_upgrade_ws = false;
            ConstHashIterator hi(headers);
            while (hi.next()) {
                const char* key = hi.getKey();
                if (!qore_ascii_strcasecmp(key, "Connection")) {
                    if (q_http_header_has_token(hi.get(), "upgrade", false)) {
                        has_conn_upgrade = true;
                    }
                } else if (!qore_ascii_strcasecmp(key, "Upgrade")) {
                    if (q_http_header_has_token(hi.get(), "websocket", true)) {
                        has_upgrade_ws = true;
                    }
                }
            }
            is_ws_upgrade = has_conn_upgrade && has_upgrade_ws;
        }
        if (!is_ws_upgrade) {
            QoreHashNode* rv = send_internal_conn_mgr(xsink, mname, meth, mpath, headers,
                msg_body, data, size, send_callback, getbody, info, timeout_ms,
                recv_callback, obj, os, is, max_chunk_size, trailer_callback, streaming, request_target,
                pre_encoded_override);
            fix_info_response_headers(info, xsink);
            return http_fields_at_top_level.load(std::memory_order_relaxed) ? rv
                : remove_http_field_copies(rv, xsink);
        }
        if (send_callback || is || os || trailer_callback || streaming) {
            xsink->raiseException("HTTP-CLIENT-UPGRADE-ERROR",
                "WebSocket Upgrade requests with streaming send/receive callbacks are not supported");
            return nullptr;
        }
        QoreHashNode* rv = send_websocket_upgrade_conn_mgr(xsink, mname, meth, mpath, headers,
            msg_body, data, size, info, timeout_ms, recv_callback, obj, request_target, pre_encoded_override);
        fix_info_response_headers(info, xsink);
        return http_fields_at_top_level.load(std::memory_order_relaxed) ? rv
            : remove_http_field_copies(rv, xsink);
    }

}

QoreHashNode* QoreHttpClientObject::send(const char* meth, const char* new_path, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, ExceptionSink* xsink) {
    return http_priv->send_internal(xsink, "send", meth, new_path, headers, nullptr, data, size, nullptr, getbody,
        info, 0, nullptr);
}

QoreHashNode* QoreHttpClientObject::send(const char* meth, const char* new_path, const QoreHashNode* headers,
    const QoreStringNode& body, bool getbody, QoreHashNode* info, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return nullptr;
    }
    return http_priv->send_internal(xsink, "send", meth, new_path, headers, *tstr, tstr->c_str(), tstr->size(),
        nullptr, getbody, info, 0, nullptr);
}

QoreHashNode* QoreHttpClientObject::send(const char* meth, const char* new_path, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, bool pre_encoded, ExceptionSink* xsink) {
    return http_priv->send_internal(xsink, "send", meth, new_path, headers, nullptr, data, size, nullptr, getbody,
        info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, false, nullptr, pre_encoded ? 1 : 0);
}

QoreHashNode* QoreHttpClientObject::send(const char* meth, const char* new_path, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, bool pre_encoded, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return nullptr;
    }
    return http_priv->send_internal(xsink, "send", meth, new_path, headers, *tstr, tstr->c_str(), tstr->size(),
        nullptr, getbody, info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, false, nullptr,
        pre_encoded ? 1 : 0);
}

QoreHashNode* QoreHttpClientObject::sendUrl(const char* meth, const QoreString& url, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, ExceptionSink* xsink) {
    HttpRequestTarget request_target;
    if (http_priv->resolveRequestUrl(xsink, url, request_target)) {
        return nullptr;
    }
    return http_priv->send_internal(xsink, "sendUrl", meth, nullptr, headers, nullptr, data, size, nullptr,
        getbody, info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, false,
        &request_target);
}

QoreHashNode* QoreHttpClientObject::sendUrl(const char* meth, const QoreString& url, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, ExceptionSink* xsink) {
    HttpRequestTarget request_target;
    if (http_priv->resolveRequestUrl(xsink, url, request_target)) {
        return nullptr;
    }
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return nullptr;
    }
    return http_priv->send_internal(xsink, "sendUrl", meth, nullptr, headers, *tstr, tstr->c_str(), tstr->size(),
        nullptr, getbody, info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, false,
        &request_target);
}

// --- conn_mgr-backed poll operations ---

extern QoreClass* QC_EVENTNOTIFIER;

class HttpClientConnMgrPollOp;

//! Acquires the connection for a redirect followed by an HttpClientConnMgrPollOp off the async I/O path
/** Acquiring a connection to a new target may block, for example while an ALPN negotiation through a proxy
    completes, so an operation driven by the async I/O controller hands this step to a callback worker; see
    HttpClientConnMgrPollOp::processRedirect()
*/
class HttpClientRedirectTask : public AsyncIoNativeTask {
public:
    //! Creates the task
    /** @param op the operation; the task takes over one reference to it
        @param pgm the program of the client
    */
    DLLLOCAL HttpClientRedirectTask(HttpClientConnMgrPollOp* op, QoreProgram* pgm) : op(op), pgm(pgm) {
    }

    DLLLOCAL ~HttpClientRedirectTask() override;

    DLLLOCAL void run(ExceptionSink* xsink) override;

    DLLLOCAL void discard(ExceptionSink* xsink) override;

    DLLLOCAL QoreProgram* getProgram() const override {
        return pgm;
    }

private:
    //! The operation (referenced)
    HttpClientConnMgrPollOp* op;
    //! The program of the client (not referenced)
    QoreProgram* pgm;
};

//! A reference to the private data of a client, held for as long as this object exists
class HttpClientPrivRef {
public:
    //! Takes a reference to \a priv, if not nullptr; the caller or the client holds one meanwhile
    DLLLOCAL HttpClientPrivRef(qore_httpclient_priv* priv) : priv(priv) {
        if (priv) {
            priv->ref();
        }
    }

    DLLLOCAL ~HttpClientPrivRef() {
        if (priv) {
            priv->deref();
        }
    }

    HttpClientPrivRef(const HttpClientPrivRef&) = delete;
    HttpClientPrivRef& operator=(const HttpClientPrivRef&) = delete;

    DLLLOCAL qore_httpclient_priv* operator->() const {
        assert(priv);
        return priv;
    }

    DLLLOCAL explicit operator bool() const {
        return priv;
    }

private:
    qore_httpclient_priv* const priv;
};

//! Poll operation that delegates to the conn_mgr for startPollSendRecv/Connect
/** The operation holds a reference to the client's object, which does not keep the client's private data once the object
    is deleted, and one to that private data (@ref priv_ref).  QoreObject::isValid() decides only whether the operation
    goes on: it can still return true while the client is being destroyed.
*/
//! Creates the action of a request that completes with the headers of its response (startPollSendAndStream())
/** The redirect of a persistent client is sent on the connection of the response: an HTTP/1.x response that is a
    redirect is read to its end first, with a limit for its size; the caller, which drives the operation, limits the
    time (qore#9677; see end_unused_response in send_internal_conn_mgr() for other clients and protocols)

    @param promise the promise of the response
    @param notifier the notifier of the operation
    @param notifier_obj the object of the notifier
    @param pin the connection that the client was pinned to when the request was started, or nullptr
    @param follow true if redirects are followed
    @param max_response_body_size the client's maximum response body size; 0 = no limit
    @param redirect_ended output: set to true by the action when a redirect response was read to its end; nullptr if it
    is not read
*/
static StreamingHeadersPromiseNotifierAction* new_streaming_headers_action(QorePromise* promise,
        QoreEventNotifier* notifier, QoreObject* notifier_obj, const HttpConnectionPin* pin, bool follow,
        int64 max_response_body_size, std::shared_ptr<std::atomic<bool>>& redirect_ended) {
    redirect_ended.reset();
    if (pin && follow && pin->get()->getProtocol() == HttpClientProtocol::H1) {
        redirect_ended = std::make_shared<std::atomic<bool>>(false);
    }
    StreamingHeadersPromiseNotifierAction* rv = new StreamingHeadersPromiseNotifierAction(promise, notifier,
        notifier_obj);
    if (redirect_ended) {
        rv->readRedirectToEnd(is_followed_redirect_status, get_max_unused_response_size(max_response_body_size),
            redirect_ended);
    }
    return rv;
}

class HttpClientConnMgrPollOp : public SocketPollOperationBase {
public:
    //! Two-phase async state for sendRecv mode.
    /** A fresh (CONNECTING) connection starts in WAITING_CONNECT; when the
        notifier signals READY, the request is submitted and the op moves
        to WAITING_RESPONSE.  A reused pool connection (already READY) skips
        WAITING_CONNECT and starts in WAITING_RESPONSE.  Connect-only mode
        (@ref connect_mode) does not use this enum — it uses the legacy
        done/notifier path.
    */
    enum class Phase { WAITING_CONNECT, WAITING_RESPONSE, WAITING_REDIRECT, DONE };

    //! Sets the number of user resets of the client's managers when the request got its manager (see
    //! qore_httpclient_priv::userDisconnectedSince(); qore#9509); called before the operation is returned
    DLLLOCAL void setDisconnectGen(uint64_t gen) {
        disconnect_gen = gen;
    }

    //! Sets the connection that the client was pinned to when the request was started, if any (qore#9677)
    /** Called after initRequest(), before the operation is returned; the redirects are sent on it only

        @param pin the connection, or nullptr
        @param ended the flag of the request submitted before, if any (see new_streaming_headers_action())
    */
    DLLLOCAL void setPin(const std::shared_ptr<HttpConnectionPin>& pin,
            const std::shared_ptr<std::atomic<bool>>& ended) {
        assert(request);
        request->pin = pin;
        redirect_ended = ended;
    }

    //! The state of a send/receive request, including any redirects followed
    /** Set once by initRequest() before the operation is returned to the caller; afterwards only accessed with
        @ref op_lock held
    */
    struct RequestState {
        //! The connection manager of the current request
        std::shared_ptr<HttpClientConnectionManagerBase> mgr;
        //! The connection manager of the client that the original request was sent with
        /** A redirect to another origin is sent with the client's manager for such requests, if it has one (see
            qore_httpclient_priv::getCrossOriginConnMgr(); qore#9201)
        */
        std::shared_ptr<HttpClientConnectionManagerBase> origin_mgr;
        //! The connection that the client was pinned to when the request was started, if any (qore#9677)
        std::shared_ptr<HttpConnectionPin> pin;
        //! The redirects followed and the origin-bound headers of the original request
        HttpRedirectChain chain;
        //! The connection of the current request
        con_info conn;
        //! The request target of the current request; percent-encoded
        std::string target;
        //! The method of the current request
        std::string method;
        //! The HTTP version claimed in the request line
        std::string http_version;
        //! The headers of the current request (referenced)
        QoreHashNode* headers = nullptr;
        //! The request body, kept to repeat the request for a redirect (referenced, or nullptr)
        BinaryNode* body = nullptr;
        //! The redirect-N and redirect-message-N keys of the request information hash (referenced, or nullptr)
        QoreHashNode* redirect_info = nullptr;
        //! The program of the client; not referenced
        QoreProgram* pgm = nullptr;
        //! The maximum number of redirects to follow
        int max_redirects = 0;
        //! The snapshot of the client's protocol map for resolving redirects (qore#9664)
        std::shared_ptr<const prot_map_t> prot_map;
        //! The snapshot of the client's default port for resolving redirects (qore#9664)
        int default_port = HTTPCLIENT_DEFAULT_PORT;
        //! True if redirect responses are followed
        bool follow = false;
        //! True if the operation completes after the response headers
        bool streaming_response = false;
        //! True if the content encoding of the response body is not decoded
        bool encoding_passthru = false;
        //! The maximum size in bytes of the decoded response body; 0 = no limit
        int64 max_response_body_size = 0;

        //! The encoding assumed for a text body whose encoding is not determined otherwise, as in the blocking API
        const QoreEncoding* body_enc = QCS_ISO_8859_1;

        //! The response body with its content encoding decoded, if it had one; see decodeResponseBody()
        /** A string when the media type of the body carries text, binary otherwise, as in the blocking API
        */
        SimpleRefHolder<SimpleValueQoreNode> decoded_body;
        //! The decoding state of the response body: 0 = not decoded yet, 1 = done, -1 = failed
        int decode_state = 0;

        //! True when the acquisition of a redirect connection has finished; valid in Phase::WAITING_REDIRECT
        bool task_done = false;
        //! The number of connections that started to drain before the request could be sent on them (qore#9700)
        int drained = 0;
        //! The connection acquired for the next request of a redirect chain (referenced), or nullptr
        /** It is installed by continuePollLocked() on the thread that drives the operation: submitting a request can
            wait for the async I/O thread, which must never happen on a callback worker with op_lock held, because
            the I/O thread can call abort() on the operation
        */
        HttpClientConnectionBase* task_conn = nullptr;
        //! The exception raised while acquiring the redirect connection, if any
        ExceptionSink task_xsink;
        //! The sandbox of the thread that started the request; redirect connections can be acquired on another
        //! thread, whose own Program context does not include a sandboxed caller
        std::shared_ptr<const QoreSandboxContext> sandbox_context = std::make_shared<const QoreSandboxContext>();

        //! Created by initRequest() on the thread that starts the request
        DLLLOCAL RequestState(const con_info& origin, http_sensitive_header_set_t extra_origin_headers = {})
                : chain(origin, std::move(extra_origin_headers)), conn(origin) {
            // the redirect task raises into task_xsink on a callback worker, and the thread that drives the operation
            // takes the exceptions from it: they are counted on no thread while they are held here (see
            // ExceptionSink::markExternallyManaged()), and counted on the driving thread when it takes them
            task_xsink.markExternallyManaged();
        }

        DLLLOCAL ~RequestState() {
            // the values held are strings, binaries, and hashes of strings, so releasing them cannot raise an
            // exception
            ExceptionSink xsink;
            if (headers) {
                headers->deref(&xsink);
            }
            if (body) {
                body->deref();
            }
            if (redirect_info) {
                redirect_info->deref(&xsink);
            }
            if (task_conn) {
                mgr->releaseConnection(task_conn);
                task_conn->deref(&xsink);
            }
            task_xsink.clear();
        }
    };

    //! Constructor for sendRecv mode — fast path (connection already READY)
    HttpClientConnMgrPollOp(QoreFuture* future, QoreEventNotifier* notifier,
            qore_httpclient_priv* priv_ref = nullptr,
            QoreObject* client_obj = nullptr,
            HttpClientConnectionBase* submitted_conn = nullptr,
            int64_t submitted_stream_id = -1,
            bool close_submitted_on_done = false)
        : future(future), notifier(notifier), priv_ref(priv_ref),
          client_obj(client_obj),
          phase(Phase::WAITING_RESPONSE),
          submitted_conn(submitted_conn),
          submitted_stream_id(submitted_stream_id),
          close_submitted_on_done(close_submitted_on_done) {
        assert(notifier);
        if (future) {
            future->ref();
        }
        notifier->ref();
        if (client_obj) {
            client_obj->ref();
        }
        if (submitted_conn) {
            submitted_conn->ref();
        }
    }

    //! Constructor for sendRecv mode — async path (connection still CONNECTING)
    /** All pending_* refs are CONSUMED (the constructor takes ownership):
        the caller passes already-ref'd pointers and does NOT deref on
        failure-after-this-call.  If construction itself fails (xsink only),
        the destructor cleans up everything.

        @param pending_conn connection in CONNECTING state — borrowed from
            @a pending_mgr's pool; the poll op releases its stream reservation
            if the op is destroyed before the request is submitted
        @param pending_mgr back-ref for stream-reservation release
        @param method request method (copied)
        @param path request path (copied)
        @param pending_headers request headers — ref CONSUMED (may be nullptr)
        @param pending_body request body as BinaryNode — ref CONSUMED (may be
            nullptr if no body); must own its backing buffer
        @param pending_promise promise paired with @a future — ref CONSUMED
        @param future future that resolves on response — poll op takes its
            own ref
        @param notifier event notifier used both for connection-ready wake
            and for response completion — poll op takes its own ref
        @param priv_ref HTTPClient priv back-reference
        @param client_obj HTTPClient QoreObject — poll op takes its own ref
    */
    HttpClientConnMgrPollOp(HttpClientConnectionBase* pending_conn,
            std::shared_ptr<HttpClientConnectionManagerBase> pending_mgr,
            std::string method, std::string path,
            QoreHashNode* pending_headers,
            BinaryNode* pending_body,
            QorePromise* pending_promise,
            QoreFuture* future, QoreEventNotifier* notifier,
            qore_httpclient_priv* priv_ref,
            QoreObject* client_obj,
            bool pending_streaming_response = false)
        : future(future), notifier(notifier), priv_ref(priv_ref),
          client_obj(client_obj),
          phase(Phase::WAITING_CONNECT),
          pending_conn(pending_conn),
          pending_mgr(std::move(pending_mgr)),
          pending_method(std::move(method)),
          pending_path(std::move(path)),
          pending_headers(pending_headers),
          pending_body(pending_body),
          pending_promise(pending_promise),
          pending_streaming_response(pending_streaming_response) {
        assert(notifier);
        assert(pending_conn);
        assert(this->pending_mgr);
        assert(pending_promise);
        assert(future);
        future->ref();
        notifier->ref();
        // Ref the pending connection to keep its priv data (including the
        // AbstractHttpPollConnectionPriv state) alive until continuePoll
        // inspects it.  Without this, a fast connect failure can evict the
        // connection from the pool and free it before our continuePoll runs,
        // leaving pending_conn pointing at freed memory.  Released in
        // clearPending() via pending_mgr->releaseConnection (stream slot)
        // and explicit pending_conn->deref().
        pending_conn->ref();
        connect_start_us = q_get_monotonic_us();
        if (client_obj) {
            client_obj->ref();
        }
        // pending_headers, pending_body, pending_promise refs were already
        // consumed by the caller — no ref() here.
    }

    //! Constructor for connect mode (already ready — signals immediately)
    /** @c client_obj must be passed: without its reference the temporary HTTPClient produced by
        `HttpConnection::getPollImpl()` is destroyed, and its connections are closed, before the first @c continuePoll
        call, which would then report the disconnect.
    */
    HttpClientConnMgrPollOp(QoreEventNotifier* notifier,
            qore_httpclient_priv* priv_ref = nullptr,
            QoreObject* client_obj = nullptr)
        : notifier(notifier), priv_ref(priv_ref),
          connect_mode(true), client_obj(client_obj) {
        if (notifier) {
            notifier->ref();
            notifier->notify();  // signal immediately so first continuePoll completes
            connect_mode_pre_notified = true;
        }
        if (client_obj) {
            client_obj->ref();
        }
    }

    //! Constructor for connect mode (connection still CONNECTING)
    /** The operation owns the stream reservation that the acquire took on @a pending_conn: it is released by
        clearPendingUnlocked() once the connection is decided, or handed over when an ALPN-negotiating connection is
        morphed (see finalizePendingConn(); qore#7309)

        @param pending_mgr the owning manager, needed to morph an ALPN-negotiating
        connection into its concrete H1/H2 form once it reports ready
    */
    HttpClientConnMgrPollOp(HttpClientConnectionBase* pending_conn,
            QoreEventNotifier* notifier,
            std::shared_ptr<HttpClientConnectionManagerBase> pending_mgr,
            qore_httpclient_priv* priv_ref = nullptr,
            QoreObject* client_obj = nullptr)
        : notifier(notifier), priv_ref(priv_ref),
          connect_mode(true), client_obj(client_obj),
          pending_conn(pending_conn), pending_mgr(std::move(pending_mgr)) {
        assert(pending_conn);
        if (notifier) {
            notifier->ref();
        }
        if (client_obj) {
            client_obj->ref();
        }
        pending_conn->ref();
        connect_start_us = q_get_monotonic_us();
    }

    //! Constructor for deferred error mode
    /** @param err the error code
        @param desc the description
        @param arg the argument of the error, if any; the operation takes a reference of its own (qore#9096)
        @param notifier signals that the error can be read
        @param priv_ref the client
        @param client_obj the object of the client
    */
    HttpClientConnMgrPollOp(const char* err, const char* desc, QoreValue arg,
            QoreEventNotifier* notifier,
            qore_httpclient_priv* priv_ref = nullptr,
            QoreObject* client_obj = nullptr)
        : notifier(notifier), priv_ref(priv_ref),
          connect_mode(true), client_obj(client_obj),
          deferred_err(err), deferred_desc(desc), deferred_arg(arg.refSelf()) {
        if (notifier) {
            notifier->ref();
        }
        if (client_obj) {
            client_obj->ref();
        }
    }

    ~HttpClientConnMgrPollOp() override {
        // Refcount is 0 at dtor — no other thread can hold a reference, so
        // we skip op_lock here.  Acquiring it would be wasted work and also
        // risk asserting under a debug mutex if the lock is ever promoted.
        ExceptionSink xsink;
        endSubmittedRequest();
        clearPendingUnlocked(&xsink);
        if (future) {
            future->deref(&xsink);
            future = nullptr;
        }
        if (notifier) {
            notifier->deref(&xsink);
            notifier = nullptr;
        }
        if (client_obj) {
            client_obj->deref(&xsink);
            client_obj = nullptr;
        }
        if (submitted_conn) {
            submitted_conn->deref(&xsink);
            submitted_conn = nullptr;
        }
        deferred_arg.discard(&xsink);
    }

    //! Releases pending-state refs and the stream reservation.
    /** Called when the poll op is destroyed, aborted, or has successfully
        transitioned out of WAITING_CONNECT.  The operation owns the stream
        reservation of @ref pending_conn while @ref pending_mgr is set: the
        submit in WAITING_CONNECT releases it after @c submitRequestWithAction
        returns, whatever its result (no submit releases a reservation,
        qore#7309), and clears @ref pending_mgr; if both pointers are still
        set here, the request was abandoned and the reservation is released.

        @par Ownership contract
        pending_headers, pending_body, pending_promise refs were consumed by
        the WAITING_CONNECT constructor; they are owned by the poll op until
        cleared here.

        @par Lock contract
        Must be called with @ref op_lock held.  See op_lock comment for the
        race this closes.
    */
    void clearPendingUnlocked(ExceptionSink* xsink) {
        if (pending_conn && pending_mgr) {
            pending_mgr->releaseConnection(pending_conn);
        }
        if (pending_conn) {
            // Release the ref acquired in the WAITING_CONNECT constructor
            pending_conn->deref(xsink);
            pending_conn = nullptr;
        }
        pending_mgr = nullptr;
        if (pending_headers) {
            pending_headers->deref(xsink);
            pending_headers = nullptr;
        }
        if (pending_body) {
            pending_body->deref();
            pending_body = nullptr;
        }
        if (pending_promise) {
            pending_promise->deref(xsink);
            pending_promise = nullptr;
        }
        releaseTaskConnUnlocked(xsink, true);
    }

    //! Releases a redirect connection that has not been installed; must be called with op_lock held
    /** @param xsink exception sink
        @param release_to_mgr true to return the connection to the connection manager
    */
    void releaseTaskConnUnlocked(ExceptionSink* xsink, bool release_to_mgr) {
        if (request && request->task_conn) {
            if (release_to_mgr) {
                request->mgr->releaseConnection(request->task_conn);
            }
            request->task_conn->deref(xsink);
            request->task_conn = nullptr;
        }
    }

    void setConnectMode() { connect_mode = true; }

    bool goalReached() const override {
        AutoLocker al(op_lock);
        // an operation that has ended reached its goal only if it ended with its result: it also ends with an
        // error, a timeout or an abort()
        if (done) {
            return goal;
        }
        if (reportsDisconnect()) {
            return false;
        }
        if (phase != Phase::WAITING_RESPONSE || !future || !future->isDone()) {
            return false;
        }
        // a failed request is not the goal: continuePoll() raises its error, which getOutput() cannot report
        if (future->isError()) {
            return false;
        }
        {
            ExceptionSink err_xsink;
            if (raiseResponseError(&err_xsink)) {
                err_xsink.clear();
                return false;
            }
        }
        // a redirect response that will be followed is not the goal
        if (isFollowedRedirectResponse()) {
            return false;
        }
        // a body that cannot be decoded is not the goal either; continuePoll() raises the error
        if (request) {
            ExceptionSink decode_xsink;
            if (decodeResponseBody(&decode_xsink)) {
                decode_xsink.clear();
                return false;
            }
        }
        return true;
    }

    //! Sets the request state of a send/receive operation
    /** Must be called before the operation is returned to the caller

        @param mgr the connection manager of the client
        @param origin the connection of the request
        @param target the request target; percent-encoded
        @param method the request method
        @param http_version the HTTP version claimed in the request line
        @param headers the request headers; the reference is consumed
        @param body the request body, or nullptr; the reference is consumed
        @param follow true if redirect responses are followed
        @param max_redirects the maximum number of redirects to follow
        @param streaming_response true if the operation completes after the response headers
        @param encoding_passthru true if the content encoding of the response body is not decoded
        @param max_response_body_size the maximum size in bytes of the decoded response body; 0 = no limit
        @param pgm the program of the client
        @param xsink exception sink
    */
    DLLLOCAL void initRequest(std::shared_ptr<HttpClientConnectionManagerBase> mgr, const con_info& origin,
            const char* target, const char* method, const char* http_version, QoreHashNode* headers,
            BinaryNode* body, bool follow, int max_redirects, bool streaming_response,
            bool encoding_passthru, int64 max_response_body_size, const QoreEncoding* body_enc, QoreProgram* pgm,
            http_sensitive_header_set_t extra_origin_headers, std::shared_ptr<const prot_map_t> prot_map,
            int default_port, ExceptionSink* xsink) {
        assert(!request);
        request.reset(new RequestState(origin, std::move(extra_origin_headers)));
        request->headers = headers;
        request->origin_mgr = mgr;
        request->mgr = std::move(mgr);
        request->target = target && target[0] ? target : "/";
        request->method = method;
        request->http_version = http_version;
        request->pgm = pgm;
        request->max_redirects = max_redirects;
        request->prot_map = std::move(prot_map);
        request->default_port = default_port;
        request->follow = follow && client_obj;
        request->streaming_response = streaming_response;
        request->encoding_passthru = encoding_passthru;
        request->max_response_body_size = max_response_body_size;
        request->body_enc = body_enc ? body_enc : QCS_ISO_8859_1;
        if (request->follow) {
            request->chain.init(*headers, xsink);
            // a redirect that repeats the request sends the body again
            request->body = body;
        } else if (body) {
            body->deref();
        }
    }

    //! Reports the send event of a request that this operation submits
    /** The blocking API reports the event in send_internal_conn_mgr(); an async operation submits its
        request itself — when its connection becomes ready, and again for each redirect it follows — so
        it reports the event where it submits.

        @param method the method of the request
        @param target the request target; percent-encoded
        @param http_version the HTTP version claimed in the request line
        @param headers the headers of the request
    */
    DLLLOCAL void reportSendEvent(const char* method, const char* target, const char* http_version,
            const QoreHashNode* headers) {
        if (!priv_ref) {
            return;
        }
        HttpClientEventSink* sink = priv_ref->getEventSink();
        if (!sink->active()) {
            return;
        }
        QoreString req_line;
        std::string target_buf;
        req_line.sprintf("%s %s HTTP/%s", method, get_reported_request_target(method, target, target_buf),
            http_version);
        sink->sendMessage(req_line, headers);
    }

    //! Attaches the event sink of the client to a request's completion action
    DLLLOCAL void attachEventSink(AbstractAsyncAction* action) {
        if (priv_ref) {
            action->setEventSink(priv_ref->getEventSink());
        }
    }

    DLLLOCAL void recordConnectTiming() {
        if (connect_start_us > 0) {
            int64_t start = connect_start_us;
            connect_start_us = 0;
            if (priv_ref) {
                HttpClientEventSink* sink = priv_ref->getEventSink();
                if (sink && sink->hasOperationWarning()) {
                    int64_t dt = q_get_monotonic_us() - start;
                    sink->recordOperationWarning("connect", dt > 0 ? dt : 0);
                }
            }
        }
    }

    QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        while (true) {
            bool acquire = false;
            ReferenceHolder<QoreHashNode> rv(continuePollLocked(xsink, acquire), xsink);
            if (!acquire) {
                return rv.release();
            }
            // The connection for the next request of a redirect chain is acquired without op_lock: acquiring it can
            // block, which must not block abort() and the other methods of the operation, and a task dispatched to
            // a callback worker takes the dispatcher's lock, which must never be taken with op_lock held (the
            // dispatcher discards tasks with its lock held when it stops).  Acquiring can also block on an async
            // I/O execution path, where a callback worker acquires the connection instead.
            if (SocketSyncPoll::onIoExecutionPath()) {
                if (dispatchRedirectTask(xsink)) {
                    AutoLocker al(op_lock);
                    done = true;
                    phase = Phase::DONE;
                    clearPendingUnlocked(xsink);
                    return nullptr;
                }
                return rv.release();
            }
            runRedirectTask(xsink);
            // the result of the acquisition is processed with op_lock held
        }
    }

    //! Continues the operation with op_lock held
    /** @param xsink exception sink
        @param acquire output: set to true if the connection for the next request of a redirect chain must be
        acquired after op_lock has been released; the operation is then in Phase::WAITING_REDIRECT and the value
        returned is the poll information for the notifier

        @return the poll information, or nullptr if the operation is done
    */
    QoreHashNode* continuePollLocked(ExceptionSink* xsink, bool& acquire) {
        // Serialize against concurrent abort().  The I/O controller's
        // Phase 2 uses a raw @c spop_base pointer captured during Phase 1,
        // so @c this stays alive until Phase 3 — but another thread can
        // still invoke abort() on us (e.g., via DelegatingPollOperation
        // dispatched abort from the controller's shutdown or an application
        // cancel path that routes evalMethod through a worker).  Without
        // this lock a racing abort nulls @ref pending_conn between
        // continueWaitingConnect's isReady() check and its pending_conn
        // deref — ASAN-confirmed SEGV at pending_conn=NULL in
        // continueWaitingConnect under QORE_IO_THREADS>=2.
        AutoLocker al(op_lock);
        // Check if HTTPClient has been deleted (matches legacy semantics
        // where continuePoll on a poll op with a deleted client throws).
        if (client_obj && !client_obj->isValid()) {
            xsink->raiseException("OBJECT-ALREADY-DELETED",
                "HTTPClient has been deleted; poll operation aborted");
            done = true;
            phase = Phase::DONE;
            // The manager's releaseConnection() is not called for the client that was destroyed, but the stream
            // reservations that the operation owns are released once on the connections themselves, which our own
            // references keep alive: the one of pending_conn while pending_mgr is set (the request's, or the
            // connect's in connect mode, qore#7309) and the one of a redirect connection that was not installed;
            // then the references are released
            if (pending_conn) {
                if (pending_mgr) {
                    pending_conn->releaseStreamReservation();
                }
                pending_conn->deref(xsink);
                pending_conn = nullptr;
            }
            pending_mgr = nullptr;
            if (request && request->task_conn) {
                request->task_conn->releaseStreamReservation();
            }
            releaseTaskConnUnlocked(xsink, false);
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        if (done) {
            return nullptr;
        }

        // A disconnect of the client (see reportsDisconnect()), checked before any phase and before a deferred error, so
        // that every operation reports it in the same way, once, and releases its resources (qore#9509, qore#9663).
        if (reportsDisconnect()) {
            if (request) {
                request->task_xsink.clear();
            }
            xsink->raiseException("SOCKET-NOT-OPEN",
                "HTTPClient was disconnected during poll operation");
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            endSubmittedRequest();
            return nullptr;
        }

#ifdef DEBUG
        // tests disconnect or delete the client here, after the checks above and before the code of the phases (qore#9663)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::PollChecked, nullptr);
#endif

        // Check for deferred connection error
        if (!deferred_err.empty()) {
            // deferred_desc is runtime-derived (it can carry a peer address or
            // strerror() text), so it must never be used as a format string
            xsink->raiseExceptionArg(deferred_err.c_str(), deferred_arg.refSelf(), "%s", deferred_desc.c_str());
            done = true;
            return nullptr;
        }

        // A redirect task is acquiring the connection for the next request of a redirect chain
        if (phase == Phase::WAITING_REDIRECT) {
            // acknowledge before checking the task state, so that a completion signal cannot be lost
            notifier->acknowledge(xsink);
            if (*xsink) {
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                return nullptr;
            }
            if (!request->task_done) {
                return getSocketPollInfoHash(xsink, SOCK_POLLIN);
            }
            request->task_done = false;
            if (request->task_xsink) {
                // the error of the task's own: a disconnect that failed the task was found by the check above, as the
                // task ended before it
                xsink->assimilate(request->task_xsink);
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                endSubmittedRequest();
                return nullptr;
            }
            // the connection is installed here, on the thread that drives the operation
            HttpClientConnectionBase* conn = request->task_conn;
            request->task_conn = nullptr;
            assert(conn);
            Phase next_phase = Phase::DONE;
            int rc = installRedirectConnection(conn, next_phase, xsink);
            if (rc > 0) {
                return reacquireConnection(acquire, xsink);
            }
            if (rc) {
                // the disconnect of the user is reported first; otherwise the request was not sent, as the connection
                // of a persistent client was closed (qore#9677)
                if (!mapUserDisconnectError(xsink)) {
                    qore_httpclient_priv::replacePinnedUnsentError(request->pin.get(), xsink);
                }
                if (!*xsink) {
                    xsink->raiseException("HTTP-CLIENT-REDIRECT-ERROR", "cannot send the redirected request to "
                        "'%s'", get_request_url_msg(request->conn, request->target).c_str());
                }
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                endSubmittedRequest();
                return nullptr;
            }
            phase = next_phase;
            // WAITING_RESPONSE falls through to the response check below
        }

        // Phase 1: WAITING_CONNECT — wait for pending_conn to transition
        // READY (then submit the request) or CLOSED (surface error).
        if (phase == Phase::WAITING_CONNECT) {
            return continueWaitingConnect(xsink, acquire);
        }

        if (future && future->isDone()) {
            // a stream error reported in the response fails the request
            if (raiseResponseError(xsink)) {
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                endSubmittedRequest();
                return nullptr;
            }
            // follow a redirect response; a redirect that is followed starts the next request
            int rc = processRedirect(xsink);
            if (rc > 0) {
                // the connection for the next request is acquired by continuePoll() without op_lock
                assert(phase == Phase::WAITING_REDIRECT);
                ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, SOCK_POLLIN), xsink);
                if (*xsink) {
                    done = true;
                    phase = Phase::DONE;
                    clearPendingUnlocked(xsink);
                    return nullptr;
                }
                acquire = true;
                return poll_info.release();
            }
            if (!rc && request && decodeResponseBody(xsink)) {
                rc = -1;
            }
            if (rc < 0) {
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                endSubmittedRequest();
                return nullptr;
            }
            done = true;
            phase = Phase::DONE;
            // the response is the goal unless the request failed; an error is raised below
            goal = !future->isError();
            if (notifier) {
                notifier->acknowledge(xsink);
            }
            // Refresh http2_active for NEGOTIATE clients (Phase 6):
            // peek the future's value for the "protocol" field without
            // consuming it (the caller reads via getOutput later).
            if (priv_ref && !future->isError()) {
                ExceptionSink peek_xsink;
                QoreValue pv = future->get(0, &peek_xsink);
                if (!peek_xsink && pv.getType() == NT_HASH) {
                    QoreValue proto = pv.get<QoreHashNode>()->getKeyValue("protocol");
                    if (proto.getType() == NT_STRING) {
                        QoreStringValueHelper proto_str(proto);
                        const char* p = proto_str->c_str();
                        // only from the client's current manager: a request that completes on a manager that
                        // another thread's request replaced and retired does not change the client (qore#7741)
                        assert(request);
                        if (!strcmp(p, "h2") && request
                                && priv_ref->getConnMgrIfPresent() == request->origin_mgr) {
                            priv_ref->http2_active = true;
                        }
                        // the response of a request of the client's own: getHttpVersion() reports the client's
                        // state (qore#7720)
                        priv_ref->last_url_protocol = 0;
                    }
                }
                pv.discard(&peek_xsink);
                peek_xsink.clear();
            }
            endSubmittedRequest();
            // If the future was rejected (error), surface the error.
            // Map HTTP1-ABORT to SOCKET-NOT-OPEN only when a user-initiated
            // disconnect closed the operation's manager (see reportsDisconnect()).
            // Other HTTP1-ABORT errors (e.g., from internal cleanup) pass
            // through with their original error code.
            if (future->isError()) {
                ExceptionSink err_xsink;
                future->get(0, &err_xsink);
                if (err_xsink.isException()) {
                    if (mapUserDisconnectError(xsink)) {
                        err_xsink.clear();
                    } else {
                        xsink->assimilate(err_xsink);
                    }
                }
            }
            return nullptr;
        }
        // Check if notifier has been signaled (for connect mode where
        // there's no future to check).  The async controller already calls
        // continuePoll() when the notifier fd is readable; avoid a nested
        // zero-timeout poll here.
        if (!future && notifier) {
            if (connect_mode && pending_conn) {
                return continueConnectMode(xsink);
            }
            if (!connect_mode_pre_notified && !connect_mode_wait_armed) {
                connect_mode_wait_armed = true;
                return getSocketPollInfoHash(xsink, SOCK_POLLIN);
            }
            notifier->acknowledge(xsink);
            done = true;
            goal = !*xsink;
            return nullptr;
        }

        // Return poll info pointing to the notifier fd (retrieved from
        // the "sock" member on self — avoids DGC cycle from storing a
        // QoreObject ref in C++ private data)
        return getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }

    //! Handles connect-only mode while the conn_mgr connection is still CONNECTING.
    DLLLOCAL QoreHashNode* continueConnectMode(ExceptionSink* xsink) {
        // acknowledge before checking the connection state: a readiness signal raised between the check and the
        // acknowledgement would otherwise be lost, leaving the operation waiting for a signal that never comes
        notifier->acknowledge(xsink);
        if (*xsink) {
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }
        bool decided = pending_conn->isClosed() || pending_conn->isReady() || pending_conn->wasReady();
        if (!decided) {
            connect_mode_wait_armed = true;
            return getSocketPollInfoHash(xsink, SOCK_POLLIN);
        }
        connect_mode_wait_armed = false;

        if (pending_conn->isClosed() && !pending_conn->wasReady()) {
            recordConnectTiming();
            if (!mapUserDisconnectError(xsink)) {
                ReferenceHolder<QoreHashNode> err_info(
                    pending_conn->getReferencedErrorInfo(), xsink);
                const char* err_str = "HTTP-CLIENT-CONNECT-ERROR";
                const char* desc_str = "connection failed during poll connect";
                // note: these values can be held in inline short string storage, which has no
                // QoreStringNode; the helpers must stay in scope while the char pointers are used
                QoreStringDataHelper ev(err_info ? err_info->getKeyValue("err") : QoreValue());
                QoreStringDataHelper dv(err_info ? err_info->getKeyValue("desc") : QoreValue());
                if (ev) {
                    err_str = ev.c_str();
                }
                if (dv) {
                    desc_str = dv.c_str();
                }
                xsink->raiseExceptionArg(err_str, err_info ? err_info->getKeyValue("arg").refSelf() : QoreValue(),
                    "%s", desc_str);
            }
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        // Morph an ALPN-negotiating connection into its concrete H1/H2 form so
        // the pool is warmed with a usable connection, exactly as the blocking
        // acquire path used to leave it.  No stream slot is reserved: this mode
        // only establishes the connection.
        // A disconnect of the client during the hand-over closed the client's connections, but not the concrete one,
        // which no manager holds then: it is closed by its release here
        if (!finalizePendingConn(false, xsink) || clientDisconnected()) {
            recordConnectTiming();
            mapUserDisconnectError(xsink);
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        recordConnectTiming();
        done = true;
        phase = Phase::DONE;
        // connect mode: the established connection is the goal
        goal = true;
        clearPendingUnlocked(xsink);
        return nullptr;
    }

    //! Morphs @ref pending_conn once it reports ready, if it needs morphing.
    /** An ALPN-negotiating connection acquired through
        @ref HttpClientConnectionManagerBase::acquireConnectionAsyncRef is transitional
        and cannot carry a request; once ready it must be handed over to a concrete
        H1/H2 connection.  Replaces @ref pending_conn with the concrete connection,
        transferring this operation's reference.

        @param reserve_stream reserve a stream slot for the request that follows
        @param xsink exception sink

        @return true to continue, false when the handover failed (an exception has
        been raised)
    */
    DLLLOCAL bool finalizePendingConn(bool reserve_stream, ExceptionSink* xsink) {
        if (!pending_conn || !pending_mgr) {
            return true;
        }
        HttpClientConnectionBase* concrete =
            pending_mgr->finalizeAsyncConnection(pending_conn, reserve_stream, xsink);
        if (!concrete || *xsink) {
            return false;
        }
        if (concrete != pending_conn) {
            ExceptionSink dx;
            pending_conn->deref(&dx);
            dx.clear();
            pending_conn = concrete;
            // the reservation of the transitional connection was handed over: the operation owns the one on the
            // concrete connection, or none without reserve_stream (qore#7309)
            if (!reserve_stream) {
                pending_mgr = nullptr;
            }
        } else {
            // finalizeAsyncConnection() added a reference we do not need — this
            // operation already holds one for pending_conn.
            ExceptionSink dx;
            concrete->deref(&dx);
            dx.clear();
        }
        return true;
    }

    //! Handles WAITING_CONNECT phase.  Waits for notifier readiness, then
    //! submits the request and transitions to WAITING_RESPONSE.
    /** @param xsink exception sink
        @param acquire output: see continuePollLocked(); set when the connection cannot take the request any more
    */
    DLLLOCAL QoreHashNode* continueWaitingConnect(ExceptionSink* xsink, bool& acquire) {
        // The first controller pass arms the notifier fd; later passes are
        // driven by the async controller when the notifier becomes readable.
        // Public poll-operation users may also call continuePoll() manually
        // before the notifier is readable; in that case keep returning the
        // same poll info instead of treating the early call as an internal
        // connection-state error.
        // acknowledge before checking the connection state: a readiness signal raised between the check and the
        // acknowledgement would otherwise be lost, leaving the operation waiting for a signal that never comes
        notifier->acknowledge(xsink);
        if (*xsink) {
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }
        // a connection that was ready and drains already signals the notifier no more (qore#9700)
        bool decided = pending_conn->isReady() || pending_conn->isDraining() || pending_conn->isClosed();
        if (!decided) {
            waiting_connect_armed = true;
            return getSocketPollInfoHash(xsink, SOCK_POLLIN);
        }
        waiting_connect_armed = false;

        // Connection reached a decided state (READY, DRAINING or CLOSED).
        if (pending_conn->isClosed()) {
            recordConnectTiming();
            if (!mapUserDisconnectError(xsink)) {
                // Surface the connection's error, if any.
                ReferenceHolder<QoreHashNode> err_info(
                    pending_conn->getReferencedErrorInfo(), xsink);
                std::string err_str = "HTTP-CLIENT-CONNECT-ERROR";
                std::string desc_str = "connection closed before READY during poll";
                if (err_info) {
                    QoreValue ev = err_info->getKeyValue("err");
                    QoreValue dv = err_info->getKeyValue("desc");
                    if (ev.getType() == NT_STRING) {
                        QoreStringValueHelper err(ev);
                        err_str = err->c_str();
                    }
                    if (dv.getType() == NT_STRING) {
                        QoreStringValueHelper desc(dv);
                        desc_str = desc->c_str();
                    }
                }
                xsink->raiseExceptionArg(err_str.c_str(), err_info ? err_info->getKeyValue("arg").refSelf() : QoreValue(),
                    "%s", desc_str.c_str());
            }
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        if (pending_conn->isDraining()) {
            return reacquireConnection(acquire, xsink);
        }

        // READY: an ALPN-negotiating connection is transitional and cannot carry
        // a request — hand it over to its concrete H1/H2 form first.  The stream
        // slot the acquire reserved moves to the concrete connection with it.
        // As above, no request is sent on a connection that a disconnect of the client left without a manager.
        if (!finalizePendingConn(true, xsink) || clientDisconnected()) {
            recordConnectTiming();
            mapUserDisconnectError(xsink);
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

#ifdef DEBUG
        // tests disconnect the client here, after the check above and before the state of the connection is read
        // (qore#9663)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::PollHandedOver, nullptr);
#endif

        // The concrete connection starts its own establishment: an adopted HTTP/2
        // connection is not usable until its preface/SETTINGS exchange completes,
        // so it reports CONNECTING again here.  Re-arm the wait on it rather than
        // submitting a request it would reject.
        if (!pending_conn->isReady() && !pending_conn->isClosed()) {
            QoreObject* notifier_obj = getReferencedSocketObject(xsink);
            if (!notifier_obj || *xsink) {
                done = true;
                phase = Phase::DONE;
                clearPendingUnlocked(xsink);
                return nullptr;
            }
            // registerReadyNotifier() consumes both references whatever it returns
            notifier->ref();
            if (pending_conn->registerReadyNotifier(notifier, notifier_obj)) {
                waiting_connect_armed = true;
                return getSocketPollInfoHash(xsink, SOCK_POLLIN);
            }
            // decided between the check and the registration — fall through and
            // let the state checks below handle it
        }
        if (pending_conn->isDraining()) {
            return reacquireConnection(acquire, xsink);
        }
        if (pending_conn->isClosed() && !pending_conn->wasReady()) {
            recordConnectTiming();
            if (!mapUserDisconnectError(xsink)) {
                ReferenceHolder<QoreHashNode> err_info(
                    pending_conn->getReferencedErrorInfo(), xsink);
                std::string err_str = "HTTP-CLIENT-CONNECT-ERROR";
                std::string desc_str = "connection closed before READY during poll";
                if (err_info) {
                    QoreValue ev = err_info->getKeyValue("err");
                    QoreValue dv = err_info->getKeyValue("desc");
                    if (ev.getType() == NT_STRING) {
                        QoreStringValueHelper err(ev);
                        err_str = err->c_str();
                    }
                    if (dv.getType() == NT_STRING) {
                        QoreStringValueHelper desc(dv);
                        desc_str = desc->c_str();
                    }
                }
                xsink->raiseExceptionArg(err_str.c_str(), err_info ? err_info->getKeyValue("arg").refSelf() : QoreValue(),
                    "%s", desc_str.c_str());
            }
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        recordConnectTiming();
#ifdef DEBUG
        // tests disconnect the client here, after the state of the connection was read and before the submit
        // (qore#9663)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::PollSubmit, nullptr);
#endif
        // Submit the request now.  Dispatch via the virtual
        // submitRequestWithAction — H1 and H2 both implement it, H3
        // raises HTTPCLIENT-NOT-IMPLEMENTED.
        ReferenceHolder<QoreObject> notifier_obj(getReferencedSocketObject(xsink), xsink);
        if (!notifier_obj || *xsink) {
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }
        // The action retains the promise and the descriptor-owning notifier object
        // until completion, even if cancellation destroys this poll operation.
        // held until the submit takes it: the send event can fail with std::bad_alloc before (qore#8772)
        ReferenceHolder<AbstractAsyncAction> action(pending_streaming_response
            ? static_cast<AbstractAsyncAction*>(
                new_streaming_headers_action(pending_promise, notifier, *notifier_obj,
                    request ? request->pin.get() : nullptr, request && request->follow,
                    request ? request->max_response_body_size : 0, redirect_ended))
            : static_cast<AbstractAsyncAction*>(
                new PromiseNotifierAction(pending_promise, notifier, *notifier_obj)), xsink);
        attachEventSink(*action);
        reportSendEvent(pending_method.c_str(), pending_path.c_str(),
            request ? request->http_version.c_str() : "1.1", pending_headers);
        const void* body_ptr = nullptr;
        size_t body_len = 0;
        if (pending_body) {
            body_ptr = pending_body->getPtr();
            body_len = pending_body->size();
        }
        int64_t stream_id = pending_conn->submitRequestWithAction(
            pending_method.c_str(), pending_path.c_str(), pending_headers,
            body_ptr, body_len, action.release(), xsink);
        // the stream reservation of the request is released once, after the submit, whatever its result: the submit
        // releases none (qore#7309); clearPendingUnlocked() releases no reservation without pending_mgr
        pending_mgr->releaseConnection(pending_conn);
        pending_mgr = nullptr;
        if (*xsink || stream_id < 0) {
            // submitRequestWithAction deref'd the action on failure
            if (refusedAsDraining(pending_conn, xsink)) {
                return reacquireConnection(acquire, xsink);
            }
            mapUserDisconnectError(xsink);
            done = true;
            phase = Phase::DONE;
            clearPendingUnlocked(xsink);
            return nullptr;
        }

        if (pending_streaming_response) {
            submitted_conn = pending_conn;
            submitted_stream_id = stream_id;
            close_submitted_on_done = true;
        }

        // Successful submit: the reservation was released above.  Release our
        // own connection ref explicitly unless it has been transferred to
        // submitted_conn for a header-only streaming poll, and null
        // pending_conn so that clearPending does not release it again.  Drop
        // the other pending refs — the future + notifier remain and will be
        // used by WAITING_RESPONSE.
        if (!pending_streaming_response) {
            pending_conn->deref(xsink);
        }
        pending_conn = nullptr;
        clearPendingUnlocked(xsink);
        phase = Phase::WAITING_RESPONSE;
        return getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }

    //! Decodes the content encoding of the final response body with the rules of the blocking API
    /** Called with op_lock held once the final response is available; the result is cached.  Unknown content
        encodings are ignored, and \c encoding_passthru leaves the body encoded, as for the blocking API
        (issue #2953).  A body that cannot be decoded raises the decoder's exception, as the blocking API does,
        rather than being returned in its encoded form.

        @return 0 if the body was decoded or needs no decoding, -1 if an exception was raised
    */
    //! Raises the error of a request whose response reports a stream error
    /** HTTP/2 and HTTP/3 connections report a stream error, such as a stream reset or a response body that exceeds
        the maximum response body size, as a response hash with \c err and \c desc keys, which the blocking API
        raises as an exception; the future itself is not rejected.

        @return true if an exception was raised
    */
    DLLLOCAL bool raiseResponseError(ExceptionSink* xsink) const {
        if (future->isError()) {
            return false;
        }
        ExceptionSink peek_xsink;
        ValueHolder rv(future->get(0, &peek_xsink), &peek_xsink);
        if (peek_xsink || rv->getType() != NT_HASH) {
            peek_xsink.clear();
            return false;
        }
        const QoreHashNode* h = rv->get<const QoreHashNode>();
        QoreValue err_val = h->getKeyValue("err");
        if (err_val.isNullOrNothing()) {
            return false;
        }
        std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
        if (err_val.getType() == NT_STRING) {
            QoreStringValueHelper err(err_val);
            err_str = err->c_str();
        }
        std::string desc_str = "request failed";
        QoreValue desc_val = h->getKeyValue("desc");
        if (desc_val.getType() == NT_STRING) {
            QoreStringValueHelper desc(desc_val);
            desc_str = desc->c_str();
        }
        xsink->raiseExceptionArg(err_str.c_str(), h->getKeyValue("arg").refSelf(), "%s", desc_str.c_str());
        return true;
    }

    DLLLOCAL int decodeResponseBody(ExceptionSink* xsink) const {
        if (request->decode_state > 0) {
            return 0;
        }
        if (request->streaming_response) {
            // the body is not returned; the part of it that arrived with the header cannot be decoded (qore#9724)
            request->decode_state = 1;
            return 0;
        }
        ExceptionSink peek_xsink;
        ValueHolder rv(future->get(0, &peek_xsink), &peek_xsink);
        if (peek_xsink || rv->getType() != NT_HASH) {
            // an error response is reported by continuePoll()
            peek_xsink.clear();
            request->decode_state = 1;
            return 0;
        }
        const QoreHashNode* resp = rv->get<const QoreHashNode>();
        QoreValue body = resp->getKeyValue("body");
        QoreValue hv = resp->getKeyValue("headers");
        if (request->encoding_passthru || body.getType() != NT_BINARY || hv.getType() != NT_HASH
            || !body.get<const BinaryNode>()->size()) {
            request->decode_state = 1;
            return 0;
        }
        const BinaryNode* bin = body.get<const BinaryNode>();
        const QoreHashNode* resp_hdr = hv.get<const QoreHashNode>();
        SimpleRefHolder<QoreStringNode> ce(get_string_header_node_ref(xsink, *resp_hdr, "content-encoding"));
        if (*xsink) {
            request->decode_state = -1;
            return -1;
        }
        std::string token;
        if (ce) {
            const char* start = ce->c_str();
            while (*start == ' ' || *start == '\t') {
                ++start;
            }
            const char* end = start;
            while (*end && *end != ',' && *end != ';' && *end != ' ') {
                ++end;
            }
            token.assign(start, end - start);
        }
        SimpleRefHolder<QoreStringNode> ct(get_string_header_node_ref(xsink, *resp_hdr, "content-type"));
        if (*xsink) {
            request->decode_state = -1;
            return -1;
        }
        std::string content_type = ct ? ct->c_str() : "";
        // a character encoding misused as a content encoding is the charset of the body
        bool charset_token = !token.empty()
            && (!qore_ascii_strncasecmp(token.c_str(), "iso", 3) || !qore_ascii_strncasecmp(token.c_str(), "utf-", 4));
        if (charset_token) {
            qore_http_media_type_param charset;
            if (content_type.empty() || !qore_find_http_media_type_param(content_type.c_str(), "charset", charset)) {
                if (content_type.empty()) {
                    content_type = "text/plain";
                }
                content_type += "; charset=";
                content_type += token;
            }
        }
        // unknown content encodings are ignored
        bool ignore_encoding = false;
        bool compressed = !token.empty() && !charset_token
            && get_decoder_for_content_encoding(token.c_str(), ignore_encoding) && !ignore_encoding;

        SimpleRefHolder<BinaryNode> decompressed;
        if (compressed) {
            qore_uncompress_to_binary_max_t dec = get_binary_decoder_for_content_encoding(token.c_str(), xsink);
            assert(dec);
            decompressed = dec ? dec(bin, request->max_response_body_size, xsink) : nullptr;
            convert_response_body_limit_error(request->max_response_body_size, xsink);
            if (*xsink) {
                xsink->appendLastDescription(": while decompressing '%s' Content-Encoding with size %lld",
                    token.c_str(), (long long)bin->size());
                request->decode_state = -1;
                return -1;
            }
        }
        // the decoded octets take the form the media type calls for, decoded by the rules shared by all HTTP
        // clients; see qore_get_http_body_charset()
        SimpleRefHolder<SimpleValueQoreNode> decoded(qore_decode_http_response_body(
            content_type.empty() ? nullptr : content_type.c_str(), decompressed ? *decompressed : bin,
            request->body_enc, xsink));
        if (!decoded) {
            // a body that is not valid in its encoding (qore#6554), as a body that cannot be decompressed
            request->decode_state = -1;
            return -1;
        }
        request->decoded_body = decoded.release();
        request->decode_state = 1;
        return 0;
    }

    //! Returns true if the completed response is a redirect that will be followed; called with op_lock held
    DLLLOCAL bool isFollowedRedirectResponse() const {
        if (!request || !request->follow || future->isError()) {
            return false;
        }
        ExceptionSink peek_xsink;
        ValueHolder rv(future->get(0, &peek_xsink), &peek_xsink);
        if (peek_xsink || rv->getType() != NT_HASH) {
            peek_xsink.clear();
            return false;
        }
        return is_followed_redirect_status(
            (int)rv->get<const QoreHashNode>()->getKeyValue("status_code").getAsBigInt());
    }

    //! Processes a completed response that may be a redirect to follow
    /** Called with op_lock held when the response future is done.  A redirect is followed with the same request
        changes as the blocking API; see qore_httpclient_priv::prepareRedirect().  The connection for the next
        request is acquired on this thread, or by a callback worker when called on an async I/O execution path,
        where acquiring a connection may not block.

        @return 1 if a redirect is being followed, 0 if the response is final, -1 if an exception was raised
    */
    DLLLOCAL int processRedirect(ExceptionSink* xsink) {
        if (!request || !request->follow || future->isError()) {
            return 0;
        }
        ExceptionSink peek_xsink;
        ValueHolder rv(future->get(0, &peek_xsink), &peek_xsink);
        if (peek_xsink || rv->getType() != NT_HASH) {
            // the final response check reports the error
            peek_xsink.clear();
            return 0;
        }
        const QoreHashNode* resp = rv->get<const QoreHashNode>();
        int code = (int)resp->getKeyValue("status_code").getAsBigInt();
        if (!is_followed_redirect_status(code)) {
            return 0;
        }

        // the redirect response is consumed here
        notifier->acknowledge(xsink);
        if (*xsink) {
            return -1;
        }
        // the next request of a persistent client needs the connection (qore#9677)
        if (redirect_ended && redirect_ended->load(std::memory_order_acquire)) {
            releaseSubmittedConnection();
        } else {
            endSubmittedRequest();
        }

        QoreValue hv = resp->getKeyValue("headers");
        const QoreHashNode* resp_headers = hv.getType() == NT_HASH ? hv.get<const QoreHashNode>() : nullptr;
        // HTTP/2 and HTTP/3 carry no reason phrase; the blocking request derives the standard one from the status
        // code (see HttpClientConnectionManagerBase::request()), so the same message is reported here
        QoreValue smv = resp->getKeyValue("status_message");
        // the message can be an inline short string, which has no node (issue #7038)
        SimpleRefHolder<QoreStringNode> derived_message(smv.getType() == NT_STRING
            ? QoreStringNodeValueHelper(smv).getReferencedValue()
            : new QoreStringNode(qore_http_client_object_ops::getHttpStatusMessage(code)));
        const QoreStringNode* status_message = *derived_message;
        // the reason phrase is the server's text, given valid in the default encoding (qore#9064)
        std::string msg = status_message && !status_message->empty() ? qore_msg_text(*status_message)
            : std::string("<no message>");

        SimpleRefHolder<QoreStringNode> loc(resp_headers
            ? get_string_header_node_ref(xsink, *resp_headers, "location")
            : nullptr);
        if (*xsink) {
            return -1;
        }
        if (!loc || loc->empty()) {
            xsink->raiseException("HTTP-CLIENT-REDIRECT-ERROR",
                "no redirect location given for status code %d: message: '%s'", code, msg.c_str());
            return -1;
        }
        if (request->chain.count >= request->max_redirects) {
            // the location is given with any password and query values masked (qore#8912, qore#9001), and not at
            // all if the parser refuses it (qore#8959)
            xsink->raiseException("HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED",
                "maximum redirections (%d) exceeded; redirect code %d to '%s' ignored (message: '%s')",
                request->max_redirects, code,
                mask_url_query_values(q_url_message_text(std::string(loc->c_str(), loc->size()))).c_str(),
                msg.c_str());
            return -1;
        }

        // the client provides the redirect policy and the event queue; hold its private data while they are used
        PrivateDataRefHolder<QoreHttpClientObject> client(client_obj, CID_HTTPCLIENT, xsink);
        if (!client) {
            if (!*xsink) {
                xsink->raiseException("OBJECT-ALREADY-DELETED",
                    "HTTPClient has been deleted; poll operation aborted");
            }
            return -1;
        }
        qore_httpclient_priv* priv = qore_httpclient_priv::get(**client);
#ifdef DEBUG
        // tests delete the client here, while this thread holds the last reference to it (qore#9663)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::PollRedirect, nullptr);
#endif
        priv->doRedirectEvent(*loc, status_message);

        HttpRedirectTarget next;
        bool has_body = request->body && request->body->size();
        if (priv->prepareRedirect(xsink, request->chain, code, status_message, resp_headers, **loc, request->conn,
            request->target, request->method.c_str(), has_body, true, next, request->prot_map.get(),
            request->default_port)) {
            return -1;
        }

        // the previous request may still reference its header hash, so the next request gets a copy
        ReferenceHolder<QoreHashNode> headers(request->headers->copy(), xsink);
        priv->applyRedirectHeaders(request->chain, next, **headers, xsink);
        if (*xsink) {
            return -1;
        }
        request->headers->deref(xsink);
        request->headers = headers.release();
        request->conn = next.conn;
        request->target = next.target;
        request->method = next.method;
        if (next.drop_body && request->body) {
            request->body->deref();
            request->body = nullptr;
        }

        if (!request->redirect_info) {
            request->redirect_info = new QoreHashNode(autoTypeInfo);
        }
        QoreStringMaker key("redirect-%d", request->chain.count);
        request->redirect_info->setKeyValue(key.c_str(), loc->refSelf(), xsink);
        QoreStringMaker mkey("redirect-message-%d", request->chain.count);
        request->redirect_info->setKeyValue(mkey.c_str(), status_message
            ? status_message->stringRefSelf()
            : nullptr, xsink);
        if (*xsink) {
            return -1;
        }

        // the redirect response has been consumed
        future->deref(xsink);
        future = nullptr;

        // the connection for the next request is acquired by continuePoll() once op_lock has been released
        phase = Phase::WAITING_REDIRECT;
        request->task_done = false;
        return 1;
    }

    //! Acquires a connection for the given target; the connection returned is referenced
    /** May block, so it must not be called on an async I/O execution path or with op_lock held

        @param mgr the connection manager
        @param target the target of the connection
        @param pin the connection that the client was pinned to when the request was started, or nullptr (qore#9677)
        @param sandbox_context the sandbox of the thread that started the request, which governs the connection
        @param xsink exception sink
    */
    DLLLOCAL static HttpClientConnectionBase* acquireRedirectConnection(
            const std::shared_ptr<HttpClientConnectionManagerBase>& mgr, const con_info& target,
            const HttpConnectionPin* pin, const QoreSandboxContext& sandbox_context, ExceptionSink* xsink) {
        QoreSandboxContextHelper sch(sandbox_context);
        // the acquire returns a reference of the caller
        return qore_httpclient_priv::acquireAsyncRequestConnection(*mgr, pin, target, xsink);
    }

    //! Returns the client's connection manager for a redirect to another origin than the original request's
    /** See qore_httpclient_priv::getCrossOriginConnMgr(); must not be called on an async I/O execution path or with
        op_lock held (qore#9201)

        @param base the connection manager of the original request
        @param xsink exception sink

        @return the manager, or nullptr if an exception was raised
    */
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getCrossOriginConnMgr(
            const std::shared_ptr<HttpClientConnectionManagerBase>& base, ExceptionSink* xsink) {
        // the client holds the manager; hold its private data while it is used
        PrivateDataRefHolder<QoreHttpClientObject> client(client_obj, CID_HTTPCLIENT, xsink);
        if (!client) {
            if (!*xsink) {
                xsink->raiseException("OBJECT-ALREADY-DELETED",
                    "HTTPClient has been deleted; poll operation aborted");
            }
            return nullptr;
        }
        return qore_httpclient_priv::get(**client)->getCrossOriginConnMgr(base, xsink);
    }

    //! Returns an immune stale_conn_mgrs replacement when a redirect's origin manager was retired by an option change
    //! (qore#9674)
    DLLLOCAL std::shared_ptr<HttpClientConnectionManagerBase> getRedirectRetryConnMgr(
            const std::shared_ptr<HttpClientConnectionManagerBase>& base, uint64_t dgen, ExceptionSink* xsink) {
        PrivateDataRefHolder<QoreHttpClientObject> client(client_obj, CID_HTTPCLIENT, xsink);
        if (!client) {
            return nullptr;
        }
        return qore_httpclient_priv::get(**client)->getRedirectRetryConnMgr(base, dgen, xsink);
    }

    //! Raises the error of a connection that closed before it could be used
    DLLLOCAL static void raiseConnectionError(HttpClientConnectionBase* conn, ExceptionSink* xsink) {
        ReferenceHolder<QoreHashNode> err_info(conn->getReferencedErrorInfo(), xsink);
        // note: these values can be held in inline short string storage, which has no QoreStringNode; the
        // helpers must stay in scope while the char pointers are used
        QoreStringDataHelper ev(err_info ? err_info->getKeyValue("err") : QoreValue());
        QoreStringDataHelper dv(err_info ? err_info->getKeyValue("desc") : QoreValue());
        xsink->raiseExceptionArg(ev ? ev.c_str() : "HTTP-CLIENT-CONNECT-ERROR",
            err_info ? err_info->getKeyValue("arg").refSelf() : QoreValue(), "%s",
            dv ? dv.c_str() : "connection closed before the redirected request could be sent");
    }

    //! Returns true if a connection refused the submit of the request because it drains, and clears the error
    /** Nothing was sent then (qore#9700).  A disconnect of the client and a cancellation of the thread are reported as
        such
    */
    DLLLOCAL bool refusedAsDraining(HttpClientConnectionBase* conn, ExceptionSink* xsink) const {
        if (!*xsink || !conn->isDraining() || clientDisconnected() || qore_http_manager_ops::isCancelPending()) {
            return false;
        }
        xsink->clear();
        return true;
    }

    //! Has the current request sent on another connection, as the server ends the one acquired for it (qore#9700)
    /** Called with op_lock held when the connection drains and nothing of the request was sent.  The connection is
        released, not closed, as it can have requests of other threads in progress; the next one is acquired like the
        connection for a redirect, a limited number of times.  A persistent client has no other connection.

        @param acquire output: set to true if a connection must be acquired (see continuePollLocked())
        @param xsink exception sink

        @return the poll information, or nullptr if an exception was raised, which ends the operation
    */
    DLLLOCAL QoreHashNode* reacquireConnection(bool& acquire, ExceptionSink* xsink) {
        // the most connections that drain before one request is sent
        constexpr int MaxDrained = 3;
        assert(request);
        assert(!*xsink);
        ReferenceHolder<QoreHashNode> poll_info(xsink);
        if (request->pin) {
            qore_http_manager_ops::raisePinnedClosed(xsink);
        } else if (++request->drained > MaxDrained) {
            xsink->raiseException("HTTP-CLIENT-CONNECT-ERROR", "the server ended %d connections in succession before "
                "the request could be sent", request->drained);
        } else {
            // the body of a request whose redirects are not followed is kept with the pending request only
            if (!request->body) {
                request->body = pending_body;
                pending_body = nullptr;
            }
            poll_info = getSocketPollInfoHash(xsink, SOCK_POLLIN);
        }
        clearPendingUnlocked(xsink);
        if (*xsink) {
            done = true;
            phase = Phase::DONE;
            return nullptr;
        }
        if (future) {
            future->deref(xsink);
            future = nullptr;
        }
        phase = Phase::WAITING_REDIRECT;
        request->task_done = false;
        acquire = true;
        return poll_info.release();
    }

    //! Starts the next request of a redirect chain on an acquired connection
    /** Called with op_lock held by continuePollLocked(), on the thread that drives the operation.  Mirrors
        startPollSendRecvConnMgr(): a ready connection receives the request immediately; otherwise the request is
        sent by continueWaitingConnect() once the connection is ready.

        @param conn the connection; the reference is consumed
        @param next_phase output: the phase for the request
        @param xsink exception sink

        @return 0 for OK, 1 if the connection drains and the request was not sent (see reacquireConnection()), -1 if an
        exception was raised
    */
    DLLLOCAL int installRedirectConnection(HttpClientConnectionBase* conn, Phase& next_phase,
            ExceptionSink* xsink) {
        ReferenceHolder<HttpClientConnectionBase> conn_holder(conn, xsink);
        HttpClientConnectionManagerBase& mgr = *request->mgr;
        // the stream reservation of the acquire is released once by this code, after the submit, or handed over to
        // the operation's pending connection below (qore#7309)
        HttpStreamReservation reservation(conn);

        ReferenceHolder<QorePromise> promise(new QorePromise(), xsink);
        ReferenceHolder<QoreFuture> new_future(promise->getFuture(xsink), xsink);
        if (*xsink) {
            return -1;
        }

        while (true) {
            if (conn->isClosed()) {
                raiseConnectionError(conn, xsink);
                mgr.closeAndEvict(conn, xsink);
                return -1;
            }

            // the server ends the connection: it takes no new request, but stays open for those in progress; it is
            // neither ready nor connecting, so there is nothing to wait for (qore#9700)
            if (conn->isDraining()) {
                return 1;
            }

            if (conn->isReady()) {
                // an ALPN-negotiating connection must be morphed into its concrete form before it can carry a
                // request
                HttpClientConnectionBase* concrete = mgr.finalizeAsyncConnection(conn, true, xsink);
                if (!concrete || *xsink) {
                    return -1;
                }
                if (concrete != conn) {
                    // the reservation of the transitional connection was handed over to the concrete one
                    reservation.dismiss();
                    reservation.reset(concrete);
                    conn_holder = concrete;
                    conn = concrete;
                } else {
                    concrete->deref(xsink);
                }
                // as in continueWaitingConnect(); the caller reports the disconnect
                if (clientDisconnected()) {
                    return -1;
                }
            }

            if (conn->isReady()) {
                ReferenceHolder<QoreObject> notifier_obj(getReferencedSocketObject(xsink), xsink);
                if (!notifier_obj || *xsink) {
                    return -1;
                }
                // held until the submit takes it: the send event can fail with std::bad_alloc before (qore#8772)
                ReferenceHolder<AbstractAsyncAction> action(request->streaming_response
                    ? static_cast<AbstractAsyncAction*>(
                        new_streaming_headers_action(*promise, notifier, *notifier_obj, request->pin.get(),
                            request->follow, request->max_response_body_size, redirect_ended))
                    : static_cast<AbstractAsyncAction*>(new PromiseNotifierAction(*promise, notifier, *notifier_obj)),
                    xsink);
                attachEventSink(*action);
                reportSendEvent(request->method.c_str(), request->target.c_str(),
                    request->http_version.c_str(), request->headers);
                int64_t stream_id = conn->submitRequestWithAction(request->method.c_str(),
                    request->target.c_str(), request->headers,
                    request->body ? request->body->getPtr() : nullptr,
                    request->body ? request->body->size() : 0, action.release(), xsink);
                reservation.release();
                if (*xsink || stream_id < 0) {
                    return refusedAsDraining(conn, xsink) ? 1 : -1;
                }
                if (request->streaming_response) {
                    submitted_conn = conn_holder.release();
                    submitted_stream_id = stream_id;
                    close_submitted_on_done = true;
                }
                future = new_future.release();
                next_phase = Phase::WAITING_RESPONSE;
                return 0;
            }

            // the connection is still connecting: send the request once it is ready
            QoreObject* notifier_obj = getReferencedSocketObject(xsink);
            if (!notifier_obj) {
                return -1;
            }
            // registerReadyNotifier() consumes both references whatever it returns
            notifier->ref();
            if (conn->registerReadyNotifier(notifier, notifier_obj)) {
                break;
            }
            // decided between the check and the registration; check again
        }

        // the operation owns the reservation from now on (see clearPendingUnlocked())
        reservation.dismiss();
        pending_conn = conn_holder.release();
        pending_mgr = request->mgr;
        pending_method = request->method;
        pending_path = request->target;
        pending_headers = request->headers->hashRefSelf();
        pending_body = request->body ? static_cast<BinaryNode*>(request->body->refSelf()) : nullptr;
        pending_promise = promise.release();
        pending_streaming_response = request->streaming_response;
        future = new_future.release();
        waiting_connect_armed = false;
        connect_start_us = q_get_monotonic_us();
        next_phase = Phase::WAITING_CONNECT;
        return 0;
    }

    //! Hands the acquisition of the next connection of a redirect chain to a callback worker
    /** Called without op_lock on an async I/O execution path while the operation is in Phase::WAITING_REDIRECT;
        a task that cannot be queued is discarded on this thread

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int dispatchRedirectTask(ExceptionSink* xsink) {
        ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(xsink), xsink);
        if (!ctl_obj) {
            return -1;
        }
        ReferenceHolder<AsyncIoControllerPriv> ctl(static_cast<AsyncIoControllerPriv*>(
            ctl_obj->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)), xsink);
        if (!ctl) {
            return -1;
        }
        // set before the operation was returned to the caller and never changed afterwards
        QoreProgram* pgm = request->pgm;
        // the work of a sandbox's request is that of the sandbox: this can be an async I/O thread, whose C++ steps do
        // not run in the sandbox's context
        AsyncIoSandboxContext task_ctx;
        if (request->sandbox_context->manager || request->sandbox_context->policy_manager
                || request->sandbox_context->isolation) {
            task_ctx = request->sandbox_context;
        }
        // the task holds a reference to the operation until it has run or been discarded
        ref();
        ctl->dispatchNativeTask(new HttpClientRedirectTask(this, pgm), std::move(task_ctx));
        return 0;
    }

    //! Runs the redirect task on a callback worker
    DLLLOCAL void runRedirectTask(ExceptionSink* xsink) {
        std::shared_ptr<HttpClientConnectionManagerBase> origin_mgr;
        std::shared_ptr<HttpConnectionPin> pin;
        con_info target;
        bool cross_origin;
        uint64_t dgen = qore_httpclient_priv::NoDisconnectGen;
        {
            AutoLocker al(op_lock);
            if (done || phase != Phase::WAITING_REDIRECT) {
                return;
            }
            origin_mgr = request->origin_mgr;
            target = request->conn;
            cross_origin = !is_same_origin(request->chain.origin, target);
            pin = request->pin;
            dgen = disconnect_gen;
        }

        // the connection is acquired without op_lock, so that the operation can be aborted meanwhile; the request
        // state and its immutable sandbox context remain valid while the operation exists
        ExceptionSink task_xsink;
        std::shared_ptr<HttpClientConnectionManagerBase> mgr;
        HttpClientConnectionBase* conn = nullptr;
        bool retried = false;
        while (true) {
            mgr = origin_mgr;
            // a redirect to another origin than the original request's is sent without the TLS settings bound to the
            // original origin, on connections of their own (qore#9201)
            if (cross_origin) {
                if (pin) {
                    // the client is persistent: the connection that it is bound to serves one origin only (qore#9677)
                    qore_httpclient_priv::raisePinnedOther(&task_xsink,
                        "a request to another origin than the client's");
                    mgr = nullptr;
                } else {
                    mgr = getCrossOriginConnMgr(mgr, &task_xsink);
                }
            }
            conn = mgr
                ? acquireRedirectConnection(mgr, target, pin.get(), *request->sandbox_context, &task_xsink)
                : nullptr;
            if (!conn && !retried && !pin && task_xsink.isException()) {
                QoreStringValueHelper err(task_xsink.getExceptionErr());
                if (!strcmp(err->c_str(), "HTTPCLIENT-SHUTDOWN")) {
                    ExceptionSink retry_xsink;
                    std::shared_ptr<HttpClientConnectionManagerBase> replacement =
                        getRedirectRetryConnMgr(origin_mgr, dgen, &retry_xsink);
                    if (replacement && !retry_xsink) {
                        task_xsink.clear();
                        origin_mgr = std::move(replacement);
                        retried = true;
                        continue;
                    }
                    retry_xsink.clear();
                }
            }
            break;
        }

        AutoLocker al(op_lock);
        if (done || phase != Phase::WAITING_REDIRECT) {
            // aborted while the connection was acquired
            if (conn) {
                mgr->releaseConnection(conn);
                conn->deref(xsink);
            }
            task_xsink.clear();
            return;
        }
        // the connection is installed by continuePollLocked(); see RequestState::task_conn
        assert(!request->task_conn);
        if (retried) {
            request->origin_mgr = origin_mgr;
        }
        if (mgr) {
            request->mgr = std::move(mgr);
        }
        request->task_conn = conn;
        request->task_xsink.assimilate(task_xsink);
        if (!conn && !request->task_xsink) {
            request->task_xsink.raiseException("HTTP-CLIENT-REDIRECT-ERROR", "cannot acquire a connection for the "
                "redirect to '%s'", get_request_url_msg(request->conn, request->target).c_str());
        }
        request->task_done = true;
        notifier->notify();
    }

    //! Reports that the redirect task could not be run
    DLLLOCAL void discardRedirectTask(ExceptionSink* xsink) {
        // tasks are never dispatched or discarded with op_lock held
        AutoLocker al(op_lock);
        if (done || phase != Phase::WAITING_REDIRECT) {
            return;
        }
        request->task_xsink.raiseException("HTTP-CLIENT-REDIRECT-ERROR", "cannot follow the redirect to '%s': the "
            "async I/O dispatcher cannot run the task that acquires the connection",
            get_request_url_msg(request->conn, request->target).c_str());
        request->task_done = true;
        notifier->notify();
    }

    //! Adds the request information of a send/receive operation to the legacy output hash
    DLLLOCAL void addRequestInfo(QoreHashNode& out, ExceptionSink* xsink) const {
        QoreValue iv = out.getKeyValue("info");
        QoreHashNode* info;
        if (iv.getType() == NT_HASH) {
            info = iv.get<QoreHashNode>();
        } else {
            info = new QoreHashNode(autoTypeInfo);
            out.setKeyValue("info", info, xsink);
            if (*xsink) {
                return;
            }
        }
        std::string target_buf;
        info->setKeyValue("request-uri", new QoreStringNodeMaker("%s %s HTTP/%s", request->method.c_str(),
            get_reported_request_target(request->method.c_str(), request->target.c_str(), target_buf),
            request->http_version.c_str()), xsink);
        info->setKeyValue("effective-url", new QoreStringNode(get_request_url(request->conn, request->target,
            request->method.c_str())), xsink);
        if (request->redirect_info) {
            ConstHashIterator hi(request->redirect_info);
            while (hi.next()) {
                info->setKeyValue(hi.getKey(), hi.get().refSelf(), xsink);
            }
        }
        if (request->chain.hops) {
            info->setKeyValue("redirects", request->chain.copyHops(), xsink);
        }
    }

    void abort(ExceptionSink* xsink) override {
        AutoLocker al(op_lock);
        done = true;
        aborted = true;
        phase = Phase::DONE;
        clearPendingUnlocked(xsink);
        endSubmittedRequest();
        cleanup(xsink);
    }

    //! Returns true if the last request ended with a result hash
    /** This is a response, or the error of an HTTP/2 or HTTP/3 stream; called with op_lock held
    */
    bool hasResponse() const {
        if (!future || !future->isDone()) {
            return false;
        }
        ExceptionSink xsink;
        ValueHolder rv(future->get(0, &xsink), &xsink);
        if (xsink) {
            xsink.clear();
            return false;
        }
        return rv->getType() == NT_HASH;
    }

    QoreValue getOutput() const override {
        AutoLocker al(op_lock);
        // the server answered a request that failed after a redirect: the caller must know it before it repeats the
        // request, so the redirects are given without a response; not if the caller itself ended the operation
        if (done && !goal && !aborted && request && request->chain.hops && !hasResponse()) {
            ExceptionSink xsink;
            ReferenceHolder<QoreHashNode> out(new QoreHashNode(autoTypeInfo), &xsink);
            addRequestInfo(**out, &xsink);
            if (xsink) {
                xsink.clear();
                return QoreValue();
            }
            return out.release();
        }
        if (!future || !future->isDone() || (!done && isFollowedRedirectResponse())) {
            return QoreValue();
        }
        // Get the result from the future (non-blocking since isDone())
        ExceptionSink xsink;
        QoreValue rv = future->get(0, &xsink);
        if (xsink) {
            xsink.clear();
            return QoreValue();
        }
        // The conn_mgr produces one canonical response shape
        // (HttpClientResponseInfo — see the hashdecl in
        // qlib/HttpClientIo/HttpClientIo.qm).  This poll op is the
        // LEGACY ADAPTER for HTTPClient::startPollSendRecv(...).getOutput()
        // and translates to the historical dual-location shape via
        // toLegacyPollApiOutputShape — see the LEGACY RESPONSE SHAPE
        // ADAPTERS block at the top of this file for the rationale.
        if (rv.getType() == NT_HASH) {
            QoreHashNode* out = nullptr;
            try {
                if (request && decodeResponseBody(&xsink)) {
                    xsink.clear();
                    rv.discard(&xsink);
                    return QoreValue();
                }
                QoreHashNode* src = rv.get<QoreHashNode>();
                out = toLegacyPollApiOutputShape(src, request ? *request->decoded_body : nullptr,
                    !request || !request->streaming_response, &xsink);
                if (out && request && !xsink) {
                    addRequestInfo(*out, &xsink);
                }
            } catch (const std::bad_alloc&) {
                // the response, and the output built from it, are released when the memory that the output needs
                // cannot be allocated (qore#8772)
                if (out) {
                    out->deref(&xsink);
                }
                rv.discard(&xsink);
                xsink.clear();
                throw;
            }
            rv.discard(&xsink);
            if (xsink) {
                xsink.clear();
                if (out) {
                    out->deref(&xsink);
                }
                return QoreValue();
            }
            return out;
        }
        return rv;
    }

    const char* getStateImpl() const override {
        if (!deferred_err.empty()) {
            return "connecting";
        }
        if (done) {
            return connect_mode ? "connected" : "received";
        }
        if (connect_mode) {
            return "connecting";
        }
        switch (phase) {
            case Phase::WAITING_CONNECT:  return "connecting";
            case Phase::WAITING_RESPONSE: return "sending";
            case Phase::WAITING_REDIRECT: return "redirecting";
            case Phase::DONE:             return "received";
        }
        return "sending";
    }

    void cleanup(ExceptionSink* xsink) {
        if (future) {
            future->deref(xsink);
            future = nullptr;
        }
        if (notifier) {
            notifier->deref(xsink);
            notifier = nullptr;
        }
    }

    //! Returns true if the client was disconnected by the user since this operation started
    //! (HTTPClient::disconnect(), or a change of the proxy; see qore_httpclient_priv::resetConnMgr())
    DLLLOCAL bool clientDisconnected() const {
        return priv_ref && priv_ref->userDisconnectedSince(disconnect_gen);
    }

    //! Returns true if this operation, which has not ended, reports a disconnect of its client; called with op_lock held
    /** The only place that decides between a disconnect and what the operation received before it (qore#9663):
        - the disconnect is reported whatever became of the connection before, also if a response or an error was
          received that the operation has not processed yet, as which of them came first is not visible to the caller
        - a result or an error that continuePoll() has returned already ended the operation (@ref done), and is never
          changed by a later disconnect
        - without a disconnect, an error of the server or of the connection is reported as it is
    */
    DLLLOCAL bool reportsDisconnect() const {
        return clientDisconnected();
    }

    //! Returns true and replaces any error in @a xsink with SOCKET-NOT-OPEN when a user reset closed this
    //! operation's manager (qore#9663)
    DLLLOCAL bool mapUserDisconnectError(ExceptionSink* xsink) const {
        if (reportsDisconnect()) {
            xsink->clear();
            xsink->raiseException("SOCKET-NOT-OPEN",
                "HTTPClient was disconnected during poll operation");
            return true;
        }
        return false;
    }

    //! Ends the request of a streaming operation that has ended, and releases its connection
    /** The connection can have requests of other threads by now, so it is closed only if this request still needs it
        to be (qore#9723); see HttpClientConnectionManagerBase::abandonRequest():
        - the response was received to its end: nothing is done, as the connection may already serve another request
        - HTTP/2 and HTTP/3: only the stream of the request is ended; the connection is closed if that fails, as the
          server could send the data of the stream without end
        - HTTP/1.1 otherwise: the connection is closed, as the rest of the response would precede the next one; the
          connection takes no other request from the decision on

        A connection that is closed here is taken out of the pool.  The pool of the request's manager decides which
        thread closes the connection, as a second closeConnection() must not run beside the first (#5814): the thread
        that takes the connection from the pool, with the pool's lock held.  A disconnect or the deletion of the client
        takes it in closeAll(), also from a manager that was retired.  A connection that is not in the pool any more is
        closed by the thread that took it, or by its last release.  A connection that another thread is closing
        (invalidated, not closed yet) ends its requests itself.  Called with op_lock held or in the destructor, never
        with a lock of the manager or of the client.
    */
    void endSubmittedRequest() {
        if (!close_submitted_on_done || !submitted_conn) {
            return;
        }
        if (request) {
            request->mgr->abandonRequest(submitted_conn, submitted_stream_id);
        } else {
            // the start call failed before it set the request; the pool drops the connection if it is closed here.  A
            // cancellation of the thread is deferred, as in abandonRequest()
            QoreCancelDeferralHelper cdh;
            ExceptionSink cancel_xsink;
            if (submitted_conn->cancelRequest(submitted_stream_id, &cancel_xsink) && cancel_xsink) {
                submitted_conn->closeConnection(&cancel_xsink);
            }
            cancel_xsink.clear();
        }
        releaseSubmittedConnection();
    }

    //! Releases the connection of a streaming request without closing it
    void releaseSubmittedConnection() {
        if (!submitted_conn) {
            return;
        }
        ExceptionSink close_xsink;
        submitted_conn->deref(&close_xsink);
        close_xsink.clear();
        submitted_conn = nullptr;
        submitted_stream_id = -1;
        close_submitted_on_done = false;
    }

private:
    QoreFuture* future = nullptr;
    QoreEventNotifier* notifier = nullptr;
    //! The private data of the client; valid until the operation is destroyed, also after the client is deleted (see
    //! qore_httpclient_priv for what an operation may use of it)
    HttpClientPrivRef priv_ref;
    //! The number of user resets of the client's managers when the request got its manager (see setDisconnectGen())
    uint64_t disconnect_gen = qore_httpclient_priv::NoDisconnectGen;
    mutable bool done = false;
    //! True if the operation has ended by reaching its goal; done is set on every terminal path, errors and abort()
    //! included
    bool goal = false;
    //! True if the caller ended the operation with abort()
    bool aborted = false;
    bool connect_mode = false;
    bool connect_mode_pre_notified = false;
    bool connect_mode_wait_armed = false;
    int64_t connect_start_us = 0;
    //! HTTPClient QoreObject (ref'd) — used to detect OBJECT-ALREADY-DELETED
    //! when the client is destroyed while the poll op is still active.
    QoreObject* client_obj = nullptr;
    std::string deferred_err;
    std::string deferred_desc;
    //! the argument of the deferred error (owned)
    QoreValue deferred_arg;

    //! Phase tracks sendRecv mode progress (WAITING_CONNECT →
    //! WAITING_RESPONSE → DONE).  Unused for @ref connect_mode.
    Phase phase = Phase::WAITING_RESPONSE;
    bool waiting_connect_armed = false;

    //! Fields valid only while @ref phase == WAITING_CONNECT.  Cleared by
    //! @ref clearPending when the request is submitted (or the op aborts).
    //! pending_conn is a borrowed pool pointer (not ref'd); pending_mgr is
    //! the back-reference used to release the stream reservation if the
    //! request is never submitted.  headers/body/promise hold their own refs.
    HttpClientConnectionBase* pending_conn = nullptr;
    std::shared_ptr<HttpClientConnectionManagerBase> pending_mgr;
    std::string pending_method;
    std::string pending_path;
    QoreHashNode* pending_headers = nullptr;
    BinaryNode* pending_body = nullptr;
    QorePromise* pending_promise = nullptr;
    bool pending_streaming_response = false;

    //! Submitted streaming-header request to close once response headers arrive.
    HttpClientConnectionBase* submitted_conn = nullptr;
    int64_t submitted_stream_id = -1;
    bool close_submitted_on_done = false;
    //! Set to true by the action of the current request when a redirect response was read to its end, so that the
    //! connection can carry the next request; nullptr if redirect responses are not read (qore#9677)
    std::shared_ptr<std::atomic<bool>> redirect_ended;

    //! The state of a send/receive request; nullptr for connect and deferred error operations
    std::unique_ptr<RequestState> request;

    //! Serializes continuePoll() vs abort()/clearPendingUnlocked() so a
    //! concurrent cancel can't null pending_* fields mid-continuePoll.  The
    //! public abort() method is reachable on any thread via
    //! evalMethod("abort") dispatch (e.g., from the I/O controller's
    //! shutdown/cancel worker path); continuePoll() runs on the owning I/O
    //! thread.  Uncontended in the common case — the lock serialises only
    //! cross-thread cancels against in-flight polls on the same op.
    mutable QoreThreadLock op_lock;
};

HttpClientRedirectTask::~HttpClientRedirectTask() {
    ExceptionSink xsink;
    op->deref(&xsink);
}

void HttpClientRedirectTask::run(ExceptionSink* xsink) {
    op->runRedirectTask(xsink);
}

void HttpClientRedirectTask::discard(ExceptionSink* xsink) {
    op->discardRedirectTask(xsink);
}

QoreObject* qore_httpclient_priv::startPollSendRecvConnMgr(ExceptionSink* xsink, QoreObject* self,
        QoreHttpClientObject* client, const char* method, const char* path,
        const void* data, size_t size, const QoreHashNode* headers,
        const QoreEncoding* body_enc, bool streaming_response, int pre_encoded_override) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "startPollSendRecv", xsink);
    if (*xsink) {
        return nullptr;
    }

    // one consistent copy of the client's URL for the whole request (qore#9291)
    ClientUrlSnapshot client_snapshot = snapshotClientUrl();
    con_info this_connection = client_snapshot.conn;
#ifdef DEBUG
    debugSetUrlAfterSnapshot();
#endif

    http_sensitive_header_set_t effective_sensitive_headers = copySensitiveHeaders();

    // Build request headers — pass body encoding so the charset parameter is
    // appended to a string body's Content-Type, matching the sync send path.
    bool keep_alive = true;
    bool host_override = false;
    ReferenceHolder<QoreHashNode> nh(getRequestHeaders(xsink, headers,
        body_enc, (data && size), false, keep_alive, host_override, false, effective_sensitive_headers.get(),
        &client_snapshot.conn, client_snapshot.proxy.has_url(), client_snapshot.default_headers.get(),
        client_snapshot.effective_enc), xsink);
    if (*xsink) {
        return nullptr;
    }

    // the request state of the operation holds its own reference to the request headers
    ReferenceHolder<QoreHashNode> request_headers(nh->hashRefSelf(), xsink);

    // the request body is copied at most once: a request sent when its connection is ready and a redirect that
    // repeats the request share the copy
    SimpleRefHolder<BinaryNode> body_node;
    auto body_node_ref = [&]() -> BinaryNode* {
        if (!data || !size) {
            return nullptr;
        }
        if (!body_node) {
            body_node = new BinaryNode;
            body_node->append(data, size);
        }
        return static_cast<BinaryNode*>(body_node->refSelf());
    };

    // Determine the path
    QoreString pathstr(client_snapshot.enc ? client_snapshot.enc : QCS_UTF8);
    bool path_already_encoded = false;
    const bool effective_pre_encoded = pre_encoded_override >= 0
        ? (pre_encoded_override != 0)
        : client_snapshot.pre_encoded_urls;
    const char* msgpath = getMsgPath(xsink, this_connection, path, pathstr, path_already_encoded,
        &client_snapshot.default_path, effective_pre_encoded);
    if (*xsink) {
        return nullptr;
    }

    // Acquire connection without waiting — a fresh connection is returned
    // in CONNECTING state so the poll op can report "connecting" until the
    // I/O thread finishes TCP/SSL setup.  Retry on HTTPCLIENT-SHUTDOWN caused
    // by a concurrent option change retiring conn_mgr before acquire (qore#9674).
    uint64_t disconnect_gen = NoDisconnectGen;
    std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder;
    HttpClientConnectionBase* conn = nullptr;
    {
        int poll_to = client_snapshot.connect_timeout_ms > 0
            ? client_snapshot.connect_timeout_ms
            : client_snapshot.timeout;
        int64 poll_deadline_us = poll_to > 0 ? q_get_monotonic_us() + (int64)poll_to * 1000 : 0;
        bool retried_same_gen = false;
        bool force_own_mgr = false;
        while (true) {
            bool mgr_is_own = false;
            mgr_holder = getConnMgr(client_snapshot, xsink, false, &disconnect_gen, force_own_mgr, &mgr_is_own);
            if (*xsink || !mgr_holder) {
                return nullptr;
            }
            // the acquire can fail for a new connection whose connect is refused, or that the server closes, before
            // the manager reserves it: the error is reported through the poll operation, as for a connection found
            // closed below, and as startPollConnect() does (qore#6111)
            ExceptionSink acquire_xsink;
            // a persistent client sends on its connection only; an error of its connection is reported in the same way
            conn = acquireAsyncRequestConnection(*mgr_holder, client_snapshot.pin.get(), this_connection,
                &acquire_xsink);
            if (!conn || acquire_xsink) {
                if (shouldRetryOnRetiredMgr(&acquire_xsink, client_snapshot.pin.get(), mgr_holder, mgr_is_own,
                        disconnect_gen, poll_deadline_us, retried_same_gen, force_own_mgr)) {
                    continue;
                }
                return deferredAcquireErrorPollOp(acquire_xsink, "received", disconnect_gen, self, xsink);
            }
            break;
        }
    }
    HttpClientConnectionManagerBase& mgr = *mgr_holder;
    // A strong ref for the duration of this function, taken by the acquire
    // while the pool held the connection (qore#6303).  The pool holds
    // its own ref, but the I/O thread may fire onConnectionClosed → deref
    // at any time — even between isClosed()/isReady() calls and
    // registerReadyNotifier — so without this extra ref the connection can
    // be freed under us.  Mirrors the comment block at
    // HttpClientConnectionManagerBase::request() for the sync path.
    //
    // The ref is EXPLICITLY RELEASED (not deref'd) into the poll op via
    // conn_local_ref_held==false once ownership transfers on each branch:
    // fast-path synchronous submit drops the ref at the end; slow-path
    // WAITING_CONNECT transfers the ref to the poll op's pending_conn slot.
    bool conn_local_ref_held = true;
    // the stream reservation of the acquire is released once by this code, after the submit, or handed over to the
    // poll operation for its deferred submit (qore#7309); it is released before the local reference
    HttpStreamReservation reservation(conn);
    auto release_local_conn_ref = [&]() {
        reservation.release();
        if (conn_local_ref_held) {
            ExceptionSink rel_xsink;
            conn->deref(&rel_xsink);
            rel_xsink.clear();
            conn_local_ref_held = false;
        }
    };
    // the reservation and the local reference are also released when the function is left with a C++ exception:
    // std::bad_alloc raised by the submit of the request (qore#8772), or by any other step that allocates memory;
    // destroyed before the reservation, after the objects declared below
    struct LocalConnRefGuard {
        decltype(release_local_conn_ref)& release;
        ~LocalConnRefGuard() {
            release();
        }
    } local_conn_ref_guard{release_local_conn_ref};

    // Create EventNotifier + Promise + Future.  The notifier is used for
    // BOTH connection-ready signaling (WAITING_CONNECT phase) and response
    // completion (WAITING_RESPONSE phase, via PromiseNotifierAction).
    ReferenceHolder<QoreEventNotifier> notifier_holder(
        new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        release_local_conn_ref();
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;

    ReferenceHolder<QorePromise> promise_holder(new QorePromise(), xsink);
    QorePromise* promise_raw = *promise_holder;
    ReferenceHolder<QoreFuture> future_holder(promise_holder->getFuture(xsink), xsink);
    if (*xsink) {
        release_local_conn_ref();
        return nullptr;
    }

    // Wrap EventNotifier in a QoreObject for the "sock" member, which the caller gets from the operation: it is created
    // for the code that calls the method (qore#9565).  The connection signals the notifier's private data and holds the
    // object only so that its descriptor stays open; if the caller deletes it, the signals do nothing
    ReferenceHolder<QoreObject> notifier_obj(
        qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    // the object's reference: taken once the object exists
    notifier_raw->ref();

    // set if a redirect response is read to its end (see new_streaming_headers_action())
    std::shared_ptr<std::atomic<bool>> redirect_ended;
    ReferenceHolder<HttpClientConnMgrPollOp> poller(xsink);
    QoreFuture* future_raw = *future_holder;
    QoreEventNotifier* notifier_for_op = *notifier_holder;

    // Returns a poll operation that reports the given error, for a connection that the server closed before the
    // request could be submitted: the error is reported through the poll operation, never raised by the start*
    // call itself, however the close and the start interleave.  Mirrors the deferred-error pattern in
    // startPollConnectConnMgr (SOCKET-CONNECT-ERROR test case).
    // the argument of the error, if any, is referenced by the operation; the caller keeps its reference (qore#9096)
    auto deferred_error = [&] (const std::string& err_str, const std::string& desc_str,
            QoreValue arg = QoreValue()) -> QoreObject* {
        // a connection that another thread is closing (invalidated, not closed yet) is left to that thread: a second
        // closeConnection() must not run beside it; the pool drops it once it is closed (#5814)
        // a draining connection can still have requests of other threads in progress (qore#9677)
        if (conn->isClosed() || (!conn->isInvalidated() && !conn->isDraining())) {
            mgr.closeAndEvict(conn, xsink);
        }
        release_local_conn_ref();

        // Signal notifier so first drivePoll wakes up and sees deferred_err
        notifier_holder->notify();

        poller = new HttpClientConnMgrPollOp(err_str.c_str(), desc_str.c_str(), arg,
            notifier_for_op, this, self);
        poller->setDisconnectGen(disconnect_gen);

        SocketPollOperationBase* p = *poller;
        ReferenceHolder<QoreObject> rv(
            qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
        // the object's now
        poller.release();
        if (!*xsink) {
            p->setSelf(*rv);
            qore_poll_op_set_member(rv, "sock", notifier_obj.release(), xsink);
            qore_poll_op_set_member(rv, "goal", new QoreStringNode("received"), xsink);
        }
        return rv.release();
    };

    // the error of a connection found closed, as the poll operation reports it
    auto closed_conn_error = [&] () -> QoreObject* {
        if (client_snapshot.pin) {
            // the request was not sent, and it can be sent on no other connection (qore#9677)
            ExceptionSink pin_xsink;
            qore_http_manager_ops::raisePinnedClosed(&pin_xsink);
            QoreStringValueHelper err(pin_xsink.getExceptionErr());
            QoreStringValueHelper desc(pin_xsink.getExceptionDesc());
            std::string err_str(err->c_str());
            std::string desc_str(desc->c_str());
            pin_xsink.clear();
            return deferred_error(err_str, desc_str);
        }
        ReferenceHolder<QoreHashNode> err_info(
            conn->getReferencedErrorInfo(), xsink);
        std::string err_str = "HTTP-CLIENT-CONNECT-ERROR";
        std::string desc_str = "connection closed before poll send/recv request";
        if (err_info) {
            QoreValue ev = err_info->getKeyValue("err");
            QoreValue dv = err_info->getKeyValue("desc");
            if (ev.getType() == NT_STRING) {
                QoreStringValueHelper err(ev);
                err_str = err->c_str();
            }
            if (dv.getType() == NT_STRING) {
                QoreStringValueHelper desc(dv);
                desc_str = desc->c_str();
            }
        }
        return deferred_error(err_str, desc_str, err_info ? err_info->getKeyValue("arg") : QoreValue());
    };

    // true if the submit failed because the connection was closed meanwhile: the error is the connection's own error,
    // or the closed-state error of a connection that is closed.  The connection's own error is matched whether or not
    // the connection is marked closed yet: its protocol operation stores the error before it marks the connection
    // closed, on the I/O thread, and a submit made in between raises the stored error while the connection still
    // looks open (#5802)
    auto closed_submit_error = [&] () -> bool {
        if (!*xsink) {
            return false;
        }
        // the submit failed on a connection that is closed or that another thread is closing (closeConnection()
        // invalidates it before it closes it, and refuses new calls meanwhile, also the read of its error below): the
        // connection was closed after it was found ready, whatever the error of the submit (#5814, qore#6111: the
        // stored error that the submit raised could no longer be matched once the connection was invalidated)
        // the same if its operation has ended and the connection is not marked as closed yet (qore#9677)
        if (conn->isClosed() || conn->isInvalidated() || qore_http_manager_ops::isOperationClosed(*conn)) {
            return true;
        }
        // a draining connection refused the request, which a persistent client can send on no other one (qore#9677)
        if (client_snapshot.pin && conn->isDraining()) {
            return true;
        }
        QoreStringValueHelper err(xsink->getExceptionErr());
        ExceptionSink info_xsink;
        ReferenceHolder<QoreHashNode> err_info(conn->getReferencedErrorInfo(), &info_xsink);
        if (!err_info) {
            return false;
        }
        QoreValue ev = err_info->getKeyValue("err");
        if (ev.getType() != NT_STRING) {
            return false;
        }
        QoreStringValueHelper conn_err(ev);
        return !strcmp(err->c_str(), conn_err->c_str());
    };

    // reports the error of a submit on a connection closed meanwhile through the poll operation
    auto deferred_submit_error = [&] () -> QoreObject* {
        if (client_snapshot.pin) {
            xsink->clear();
            return closed_conn_error();
        }
        QoreStringValueHelper err(xsink->getExceptionErr());
        QoreStringValueHelper desc(xsink->getExceptionDesc());
        std::string err_str(err->c_str());
        std::string desc_str(desc->c_str());
        ValueHolder arg(xsink->getExceptionArg().refSelf(), nullptr);
        xsink->clear();
        // a connection closed by HTTPClient::disconnect() is reported as such by the operation, which checks the
        // generation before its deferred error
        return deferred_error(err_str, desc_str, *arg);
    };

    if (conn->isClosed()) {
        // Rare: the connection transitioned to CLOSED between async acquire
        // and here.
        return closed_conn_error();
    }

    // An ALPN-negotiating connection is transitional and cannot carry a request.
    // When ALPN is already decided — the controller can finish the handshake
    // while this thread is still inside acquireConnectionAsyncRef, which on loopback
    // is the common case — morph it now, so every path below (the fast-path
    // submit in particular) works with a connection that can accept a request.
    // A connection that is still CONNECTING is morphed by the poll op instead,
    // when it reports ready.
#ifdef DEBUG
    // tests that hold the finalize have the request wait for its connection to be ready, so that it reaches the hold
    if (qore_dbg_http_hold_armed(QoreDbgHttpHoldPoint::Finalize)) {
        ExceptionSink ready_xsink;
        // a hang guard only: the test's connection becomes ready
        conn->waitForReadyOrError(60000, &ready_xsink);
        ready_xsink.clear();
    }
#endif
    if (conn->isReady()) {
#ifdef DEBUG
        // tests hold the finalize to order it with a close of the connection by another thread
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Finalize);
#endif
        HttpClientConnectionBase* concrete = mgr.finalizeAsyncConnection(conn, true, xsink);
        if (!concrete || *xsink) {
            // the connection was closed after it was found ready (by the server, or by another thread, which
            // invalidated it): the hand-over refuses it as a closed connection refuses a submit, and the error is
            // reported through the poll operation, as for a connection found closed (qore#6301)
            if (*xsink) {
                QoreStringValueHelper err(xsink->getExceptionErr());
                // whatever the error, a disconnect of the client meanwhile is reported by the operation
                if (!strcmp(err->c_str(), "HTTPCLIENT-STATE-ERROR") || userDisconnectedSince(disconnect_gen)) {
                    return deferred_submit_error();
                }
            }
            release_local_conn_ref();
            return nullptr;
        }
        if (concrete != conn) {
            // the reservation of the transitional connection was handed over to the concrete one
            reservation.dismiss();
            release_local_conn_ref();
            conn = concrete;
            conn_local_ref_held = true;  // adopt the reference finalize returned
            reservation.reset(concrete);
        } else {
            ExceptionSink dx;
            concrete->deref(&dx);  // drop the extra reference finalize added
            dx.clear();
        }
        // a disconnect of the client during the hand-over closed the client's connections, but not the concrete one,
        // which no manager holds then: no request is sent on it, and the operation reports the disconnect
        if (userDisconnectedSince(disconnect_gen)) {
            return deferred_error("SOCKET-NOT-OPEN", "HTTPClient was disconnected during poll operation");
        }
    }

    if (conn->isReady()) {
        // Fast path: pool hit (or the controller finished the handshake
        // between async acquire and here).  Submit synchronously, just
        // like the pre-async implementation.  Dispatches via the virtual
        // HttpClientConnectionBase::submitRequestWithAction, so H1 and H2
        // are both supported.
        // held until the submit takes it: the send event can fail with std::bad_alloc before (qore#8772)
        ReferenceHolder<AbstractAsyncAction> action(streaming_response
            ? static_cast<AbstractAsyncAction*>(
                new_streaming_headers_action(promise_raw, notifier_raw, *notifier_obj, client_snapshot.pin.get(),
                    !client_snapshot.redirect_passthru, client_snapshot.max_response_body_size, redirect_ended))
            : static_cast<AbstractAsyncAction*>(
                new PromiseNotifierAction(promise_raw, notifier_raw, *notifier_obj)), xsink);
        action->setEventSink(event_sink);
        reportPollSendEvent(method, msgpath, *nh, client_snapshot.http11);
#ifdef DEBUG
        // tests submit the request only once the I/O thread has marked the connection closed
        qore_dbg_http_wait_submit_after_close();
        // tests hold the submit to order it with a concurrent close of the connection
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Submit);
#endif
        int64_t stream_id = conn->submitRequestWithAction(method, msgpath,
            *nh, data, size, action.release(), xsink);
        // released after the submit, whatever its result
        reservation.release();
#ifdef DEBUG
        // tests hold a failed submit to order it with a close that invalidates the connection
        if (*xsink) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::SubmitFailed);
        }
#endif
        if (closed_submit_error()) {
            // the server closed the connection after it was found ready (the I/O thread marked it closed in the
            // meantime): reported like a connection found closed above
            return deferred_submit_error();
        }
        if (*xsink || stream_id < 0) {
            release_local_conn_ref();
            return nullptr;
        }
        poller = new HttpClientConnMgrPollOp(future_raw, notifier_for_op,
            this, self, streaming_response ? conn : nullptr, stream_id,
            streaming_response);

        // Drop our local promise ref — the action owns one now.
        promise_holder.release()->deref(xsink);
    } else {
        // Slow path: the connection is still CONNECTING.  Register the
        // notifier for the READY/CLOSED transition and store the request
        // parameters in the poll op for deferred submission.
        notifier_raw->ref();
        notifier_obj->ref();
        bool queued = conn->registerReadyNotifier(notifier_raw, *notifier_obj);
        if (!queued) {
            // Race: the connection decided state between our check and the
            // register call.  registerReadyNotifier() consumes the refs we
            // passed in regardless of outcome (on failure the priv derefs
            // them internally before returning false — see
            // AbstractHttpPollConnectionPriv::registerReadyNotifier).
            // Do NOT deref again here: that was a double-deref, observed as
            // a PromiseNotifierAction ctor SIGABRT in concurrent-submit
            // under QORE_IO_THREADS>=2 when this slow path raced with
            // onConnectionReady.
            if (conn->isClosed()) {
                // Race: connection closed between the !queued check and
                // this isClosed() branch.  Surface as DEFERRED error on the
                // poll op, not synchronously — same rationale as the early
                // isClosed() path above (SSE async connect test expects
                // SOCKET-CONNECT-ERROR to come through drivePoll()).
                return closed_conn_error();
            }
            // READY now — fall into the fast-path synchronous submit.
            // held until the submit takes it, as above
            ReferenceHolder<AbstractAsyncAction> action(streaming_response
                ? static_cast<AbstractAsyncAction*>(
                    new_streaming_headers_action(promise_raw, notifier_raw, *notifier_obj, client_snapshot.pin.get(),
                        !client_snapshot.redirect_passthru, client_snapshot.max_response_body_size, redirect_ended))
                : static_cast<AbstractAsyncAction*>(
                    new PromiseNotifierAction(promise_raw, notifier_raw, *notifier_obj)), xsink);
            action->setEventSink(event_sink);
            reportPollSendEvent(method, msgpath, *nh, client_snapshot.http11);
#ifdef DEBUG
            qore_dbg_http_wait_submit_after_close();
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::Submit);
#endif
            int64_t stream_id = conn->submitRequestWithAction(method,
                msgpath, *nh, data, size, action.release(), xsink);
            // released after the submit, whatever its result
            reservation.release();
            if (closed_submit_error()) {
                // closed by the server meanwhile: reported by the poll operation, as above
                return deferred_submit_error();
            }
            if (*xsink || stream_id < 0) {
                release_local_conn_ref();
                return nullptr;
            }
            poller = new HttpClientConnMgrPollOp(future_raw, notifier_for_op,
                this, self, streaming_response ? conn : nullptr, stream_id,
                streaming_response);
            promise_holder.release()->deref(xsink);
        } else {
            // Queued: build a WAITING_CONNECT poll op that will submit
            // the request once the notifier fires.  All pending_* refs
            // are CONSUMED by the constructor.
            QoreHashNode* headers_raw = nh.release();  // ref consumed
            BinaryNode* body_raw = body_node_ref();  // nullable, ref consumed
            QorePromise* promise_raw_consumed = promise_holder.release();
            // the poll operation owns the reservation from now on (see clearPendingUnlocked())
            reservation.dismiss();
            poller = new HttpClientConnMgrPollOp(conn, mgr_holder,
                std::string(method), std::string(msgpath),
                headers_raw, body_raw, promise_raw_consumed,
                future_raw, notifier_for_op, this, self, streaming_response);
        }
    }

    // the request state lets the operation report the request and follow redirects; a redirect that repeats the
    // request sends the body again
    poller->setDisconnectGen(disconnect_gen);
    poller->initRequest(mgr_holder, this_connection, msgpath, method, client_snapshot.http11 ? "1.1" : "1.0",
        request_headers.release(), client_snapshot.redirect_passthru ? nullptr : body_node_ref(),
        !client_snapshot.redirect_passthru, client_snapshot.max_redirects,
        streaming_response, client_snapshot.encoding_passthru, client_snapshot.max_response_body_size,
        client_snapshot.assumed_encoding, getProgram(),
        std::move(effective_sensitive_headers), client_snapshot.prot_map, client_snapshot.default_port, xsink);
    if (*xsink) {
        release_local_conn_ref();
        return nullptr;
    }
    poller->setPin(client_snapshot.pin, redirect_ended);

    // Release our local ref on the connection now that ownership has
    // transferred to the poll op (WAITING_CONNECT ctor did pending_conn->ref())
    // or the request has been submitted (fast paths above).  Must run before
    // returning — doing it after rv.release() is also fine, but we drop it
    // here to minimise the window where we still hold it unnecessarily.
    release_local_conn_ref();

    // Wrap in SocketPollOperation QoreObject
    SocketPollOperationBase* p = *poller;
    ReferenceHolder<QoreObject> rv(
        qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
    // the object's now
    poller.release();
    if (!*xsink) {
        p->setSelf(*rv);
        qore_poll_op_set_member(rv, "sock", notifier_obj.release(), xsink);
        qore_poll_op_set_member(rv, "goal", new QoreStringNode("received"), xsink);
    }
    return rv.release();
}

QoreObject* qore_httpclient_priv::deferredAcquireErrorPollOp(ExceptionSink& acquire_xsink, const char* goal,
        uint64_t disconnect_gen, QoreObject* self, ExceptionSink* xsink) {
    // an event that is not an exception (such as a thread exit) is not deferred
    if (acquire_xsink && !acquire_xsink.isException()) {
        xsink->assimilate(acquire_xsink);
        return nullptr;
    }
    // Extract error info for deferred raising
    std::string err_str = "SOCKET-CONNECT-ERROR";
    std::string desc_str = "connection failed";
    ValueHolder acquire_arg(xsink);
    // (a disconnect meanwhile is reported by the operation, which checks the generation before its deferred error)
    if (acquire_xsink.isException()) {
        QoreValue err_val = acquire_xsink.getExceptionErr();
        QoreValue desc_val = acquire_xsink.getExceptionDesc();
        if (err_val.getType() == NT_STRING) {
            QoreStringValueHelper err(err_val);
            err_str = err->c_str();
        }
        if (desc_val.getType() == NT_STRING) {
            QoreStringValueHelper desc(desc_val);
            desc_str = desc->c_str();
        }
        acquire_arg = acquire_xsink.getExceptionArg().refSelf();
    }
    acquire_xsink.clear();

    ReferenceHolder<QoreEventNotifier> notifier_holder(
        new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        return nullptr;
    }
    notifier_holder->notify();

    QoreEventNotifier* notifier_raw = *notifier_holder;
    ReferenceHolder<QoreObject> notifier_obj(
        qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    // the object's reference: taken once the object exists
    notifier_raw->ref();

    // Create poll op with deferred error — constructor refs notifier,
    // holder will deref its own ref on scope exit
    QoreEventNotifier* notifier_for_op = *notifier_holder;
    ReferenceHolder<HttpClientConnMgrPollOp> poller(
        new HttpClientConnMgrPollOp(err_str.c_str(), desc_str.c_str(), *acquire_arg,
            notifier_for_op, this, self), xsink);
    poller->setDisconnectGen(disconnect_gen);

    SocketPollOperationBase* p = *poller;
    ReferenceHolder<QoreObject> rv(
        qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
    // the object's now
    poller.release();
    if (!*xsink) {
        p->setSelf(*rv);
        qore_poll_op_set_member(rv, "sock", notifier_obj.release(), xsink);
        qore_poll_op_set_member(rv, "goal", new QoreStringNode(goal), xsink);
    }
    return rv.release();
}

QoreObject* qore_httpclient_priv::startPollConnectConnMgr(ExceptionSink* xsink, QoreObject* self,
        QoreHttpClientObject* client) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "startPollConnect", xsink);
    if (*xsink) {
        return nullptr;
    }

    // issue #9291: one consistent copy of the URL taken under the client's lock, with the proxy URL (qore#9509)
    ClientUrlSnapshot client_snapshot = snapshotClientUrl();
#ifdef DEBUG
    // tests change the client's settings here, after the copy (qore#9509)
    debugSetUrlAfterSnapshot();
#endif
    const con_info& this_connection = client_snapshot.conn;

    // Acquire connection without waiting.  A fresh connection is returned
    // in CONNECTING state so the returned poll op can report "connecting"
    // until the async I/O controller finishes TCP/SSL setup.  Retry on
    // HTTPCLIENT-SHUTDOWN caused by a concurrent option change retiring
    // conn_mgr before acquire (qore#9674).
    uint64_t disconnect_gen = NoDisconnectGen;
    std::shared_ptr<HttpClientConnectionManagerBase> mgr_holder;
    HttpClientConnectionBase* conn = nullptr;
    {
        int poll_to = client_snapshot.connect_timeout_ms > 0
            ? client_snapshot.connect_timeout_ms
            : client_snapshot.timeout;
        int64 poll_deadline_us = poll_to > 0 ? q_get_monotonic_us() + (int64)poll_to * 1000 : 0;
        bool retried_same_gen = false;
        bool force_own_mgr = false;
        while (true) {
            bool mgr_is_own = false;
            mgr_holder = getConnMgr(client_snapshot, xsink, false, &disconnect_gen, force_own_mgr, &mgr_is_own);
            if (*xsink || !mgr_holder) {
                return nullptr;
            }
            // acquireConnectionAsyncRef can still fail synchronously before a controller
            // operation is submitted, for example on invalid setup.  Capture the error
            // and return a poll op that defers it to the continuePoll loop, matching
            // legacy startPollConnect behavior.
            ExceptionSink connect_xsink;
            // a persistent client is connected already, unless its connection has been closed (qore#9677)
            conn = acquireAsyncRequestConnection(*mgr_holder, client_snapshot.pin.get(), this_connection,
                &connect_xsink);
            if (!conn || connect_xsink) {
                if (shouldRetryOnRetiredMgr(&connect_xsink, client_snapshot.pin.get(), mgr_holder, mgr_is_own,
                        disconnect_gen, poll_deadline_us, retried_same_gen, force_own_mgr)) {
                    continue;
                }
                return deferredAcquireErrorPollOp(connect_xsink, "connect", disconnect_gen, self, xsink);
            }
            break;
        }
    }
    HttpClientConnectionManagerBase& mgr = *mgr_holder;

    // the acquire returned a reference of this function, taken while the pool held the connection: a close of the
    // client's connections by another thread can release the pool's reference at any time, and a failed hand-over
    // below evicts it (qore#6303); it is released when the function returns, discarding any exception, as the other
    // releases here do
    struct ConnRefGuard {
        HttpClientConnectionBase* c;
        ~ConnRefGuard() {
            ExceptionSink rel_xsink;
            c->deref(&rel_xsink);
            rel_xsink.clear();
        }
    };
    ConnRefGuard conn_ref{conn};

#ifdef DEBUG
    // tests that hold the finalize have the connect wait for its connection to be ready, so that it hands the
    // connection over itself
    if (qore_dbg_http_hold_armed(QoreDbgHttpHoldPoint::Finalize)) {
        ExceptionSink ready_xsink;
        // a hang guard only: the test's connection becomes ready
        conn->waitForReadyOrError(60000, &ready_xsink);
        ready_xsink.clear();
    }
#endif
    // If already ready, return a poll op that completes on first continuePoll
    if (conn->isReady()) {
        // Morph a transitional ALPN-negotiating connection so the pool is left
        // holding a usable connection, as the blocking acquire path did.  A
        // failure here is not fatal for a connect-only operation: the connect
        // itself succeeded, so report success and let the pool entry go.
        ExceptionSink fin_xsink;
        HttpClientConnectionBase* concrete =
            mgr.finalizeAsyncConnection(conn, false, &fin_xsink);
        fin_xsink.clear();
        if (concrete) {
            // finalizeAsyncConnection() returns an owned reference; the acquire's
            // stream slot is on `conn`: a negotiating connection that was handed
            // over has given it back already (swapNegotiatedConnection()), and the
            // concrete connection, which may be pooled by now, has no slot of this
            // call to give back
            if (concrete == conn) {
                mgr.releaseConnection(concrete);
            }
            ExceptionSink dx;
            concrete->deref(&dx);
            dx.clear();
        } else {
            mgr.releaseConnection(conn);
        }
        ReferenceHolder<QoreEventNotifier> notifier_holder(
            new QoreEventNotifier(xsink), xsink);
        if (*xsink || !notifier_holder->isValid()) {
            return nullptr;
        }
        QoreEventNotifier* notifier_raw = *notifier_holder;
        ReferenceHolder<QoreObject> notifier_obj(
            qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
        // the object's reference: taken once the object exists
        notifier_raw->ref();

        QoreEventNotifier* notifier_for_op = *notifier_holder;
        ReferenceHolder<HttpClientConnMgrPollOp> poller(
            new HttpClientConnMgrPollOp(notifier_for_op, this, self), xsink);
        poller->setDisconnectGen(disconnect_gen);
        SocketPollOperationBase* p = *poller;
        ReferenceHolder<QoreObject> rv(
            qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
        // the object's now
        poller.release();
        if (!*xsink) {
            p->setSelf(*rv);
            qore_poll_op_set_member(rv, "sock", notifier_obj.release(), xsink);
            qore_poll_op_set_member(rv, "goal", new QoreStringNode("connect"), xsink);
        }
        return rv.release();
    }

    // Not ready yet — create EventNotifier and register for readiness
    ReferenceHolder<QoreEventNotifier> notifier_holder(
        new QoreEventNotifier(xsink), xsink);
    if (*xsink || !notifier_holder->isValid()) {
        mgr.releaseConnection(conn);
        return nullptr;
    }
    QoreEventNotifier* notifier_raw = *notifier_holder;

    // Wrap in QoreObject
    ReferenceHolder<QoreObject> notifier_obj(
        qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), notifier_raw), xsink);
    // the object's reference: taken once the object exists
    notifier_raw->ref();

    // Register notifier on the connection's ready_notifiers
    notifier_raw->ref();
    notifier_obj->ref();
    bool queued = conn->registerReadyNotifier(notifier_raw, *notifier_obj);
    if (!queued) {
        // Already decided (ready or failed) between our check and registration.
        // registerReadyNotifier() consumes the refs we passed in regardless of
        // outcome — see AbstractHttpPollConnectionPriv::registerReadyNotifier.
        // Do NOT deref again here.
        mgr.releaseConnection(conn);
        // wasReady() is latched on the CONNECTING → READY transition and never
        // cleared, so a CONNECTING → READY → CLOSED race (e.g., peer drops the
        // accepted socket immediately) still satisfies the connect goal.
        if (conn->isReady() || conn->wasReady()) {
            // Connect succeeded — return a poll op that completes on first continuePoll
            ReferenceHolder<QoreEventNotifier> n2_holder(
                new QoreEventNotifier(xsink), xsink);
            if (*xsink || !n2_holder->isValid()) {
                return nullptr;
            }
            QoreEventNotifier* n2_raw = *n2_holder;
            ReferenceHolder<QoreObject> n2_obj(
                qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), n2_raw), xsink);
            // the object's reference: taken once the object exists
            n2_raw->ref();

            QoreEventNotifier* n2_for_op = *n2_holder;
            ReferenceHolder<HttpClientConnMgrPollOp> poller(
                new HttpClientConnMgrPollOp(n2_for_op, this, self), xsink);
            poller->setDisconnectGen(disconnect_gen);
            SocketPollOperationBase* p = *poller;
            ReferenceHolder<QoreObject> rv(
                qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
            // the object's now
            poller.release();
            if (!*xsink) {
                p->setSelf(*rv);
                qore_poll_op_set_member(rv, "sock", n2_obj.release(), xsink);
                qore_poll_op_set_member(rv, "goal", new QoreStringNode("connect"), xsink);
            }
            return rv.release();
        }
        // Truly never connected — surface the underlying error if available.
        ReferenceHolder<QoreHashNode> err_info(
            conn->getReferencedErrorInfo(), xsink);
        std::string err_str = "HTTP-CLIENT-CONNECT-ERROR";
        std::string desc_str = "connection failed during poll connect";
        if (err_info) {
            QoreValue ev = err_info->getKeyValue("err");
            QoreValue dv = err_info->getKeyValue("desc");
            if (ev.getType() == NT_STRING) {
                QoreStringValueHelper err(ev);
                err_str = err->c_str();
            }
            if (dv.getType() == NT_STRING) {
                QoreStringValueHelper desc(dv);
                desc_str = desc->c_str();
            }
        }
        // Surface the error as a DEFERRED error on the returned poll op rather
        // than raising synchronously — callers expect the error to arrive
        // through drivePoll(), not from startPollConnect() itself.  Mirrors the
        // acquireConnectionAsyncRef() fast-fail path above and the isClosed() path
        // in startPollSendRecvConnMgr().  Raising here made the connect-to-dead-
        // port test case fail intermittently whenever the connection was decided
        // in the window between the isReady() check above and
        // registerReadyNotifier() — on loopback the RST is immediate, so which
        // side of that window the failure lands on is pure thread timing.
        ReferenceHolder<QoreEventNotifier> err_notifier_holder(
            new QoreEventNotifier(xsink), xsink);
        if (*xsink || !err_notifier_holder->isValid()) {
            return nullptr;
        }
        // signal immediately so the first drivePoll() wakes up and sees the
        // deferred error
        err_notifier_holder->notify();

        QoreEventNotifier* err_notifier_raw = *err_notifier_holder;
        ReferenceHolder<QoreObject> err_notifier_obj(
            qore_new_caller_object(self, QC_EVENTNOTIFIER, getProgram(), err_notifier_raw), xsink);
        // the object's reference: taken once the object exists
        err_notifier_raw->ref();

        // the constructor refs the notifier; the holder derefs its own ref on
        // scope exit
        QoreEventNotifier* err_notifier_for_op = *err_notifier_holder;
        ReferenceHolder<HttpClientConnMgrPollOp> err_poller(
            new HttpClientConnMgrPollOp(err_str.c_str(), desc_str.c_str(),
                err_info ? err_info->getKeyValue("arg") : QoreValue(), err_notifier_for_op, this, self), xsink);
        err_poller->setDisconnectGen(disconnect_gen);
        SocketPollOperationBase* err_p = *err_poller;
        ReferenceHolder<QoreObject> err_rv(
            qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *err_poller), xsink);
        // the object's now
        err_poller.release();
        if (!*xsink) {
            err_p->setSelf(*err_rv);
            qore_poll_op_set_member(err_rv, "sock", err_notifier_obj.release(), xsink);
            qore_poll_op_set_member(err_rv, "goal", new QoreStringNode("connect"), xsink);
        }
        return err_rv.release();
    }

    // The connect-mode poll op takes a reference of its own to observe the final
    // READY/CLOSED state, and the stream reservation of the acquire: it releases
    // it once the connection is decided, or hands it over when it morphs an
    // ALPN-negotiating connection (qore#7309: it released it here, and the poll
    // op released it again)

    // Create poll op — no future for connect, just notifier signaling
    QoreEventNotifier* notifier_for_op = *notifier_holder;
    ReferenceHolder<HttpClientConnMgrPollOp> poller(
        new HttpClientConnMgrPollOp(conn, notifier_for_op, mgr_holder, this, self), xsink);
    poller->setDisconnectGen(disconnect_gen);

    SocketPollOperationBase* p = *poller;
    ReferenceHolder<QoreObject> rv(
        qore_new_caller_object(self, QC_SOCKETPOLLOPERATION, getProgram(), *poller), xsink);
    // the object's now
    poller.release();
    if (!*xsink) {
        p->setSelf(*rv);
        qore_poll_op_set_member(rv, "sock", notifier_obj.release(), xsink);
        qore_poll_op_set_member(rv, "goal", new QoreStringNode("connect"), xsink);
    }
    return rv.release();
}

QoreHashNode* QoreHttpClientObject::readHTTPChunkConnMgr(int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readHTTPChunk", xsink);
    if (*xsink) {
        return nullptr;
    }
    return http_priv->readStreamingChunk(nullptr, timeout_ms, xsink);
}

QoreHashNode* qore_httpclient_priv::readStreamingChunk(QoreChannel* expected, int timeout_ms, ExceptionSink* xsink) {
    QoreChannel* ch_raw = nullptr;
    bool replaced = false;
    {
        SafeLocker sl(msock->m);
        if (expected && streaming_recv_channel != expected) {
            replaced = true;
        } else if (streaming_recv_channel) {
            // the data that came with the response header (qore#9718), or that a read of the whole body received before
            // it timed out (qore#8991), comes first
            if (streaming_pending_body) {
                // the data is taken after the hash for it is made, so that it stays for the next read if there is no
                // memory for the hash
                ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
                result->setKeyValue("body", streaming_pending_body->binRefSelf(), xsink);
                streaming_pending_body->deref();
                streaming_pending_body = nullptr;
                return result.release();
            }
            ch_raw = streaming_recv_channel;
            ch_raw->ref();
        }
    }
    if (replaced) {
        // data that is still in the channel is not read: what came before it can have been released with the response
        if (raiseIfCut(expected, xsink)) {
            return nullptr;
        }
        // another read of the response has read its end
        return new QoreHashNode(autoTypeInfo);
    }
    if (!ch_raw) {
        // No channel — not in conn_mgr streaming mode
        return nullptr;
    }
    ReferenceHolder<QoreChannel> ch(ch_raw, xsink);
#ifdef DEBUG
    // tests give up the response here, as while the read waits (qore#9828)
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamReadWait);
#endif

    HttpClientEventSink* event_sink = getEventSink();
    int64_t wait_start_us = event_sink ? q_get_monotonic_us() : 0;
    bool timed_out = false;
    bool has_value = false;
    // the connection of the response is not kept with its channel, so no read pass can be requested; data that comes
    // after the limit stays in the channel for the next read
    HttpClientProgressWait pw(timeout_ms, ch->getHttpProgress(), nullptr);
    ValueHolder rv(ch->recv(0, xsink, timed_out, has_value, &pw), xsink);
    if (*xsink) {
        SafeLocker sl(msock->m);
        clearStreamingChannel(*ch);
        return nullptr;
    }
    if (timed_out) {
        if (event_sink) {
            int64_t dt = q_get_monotonic_us() - wait_start_us;
            event_sink->recordOperationWarning("recv", dt > 0 ? dt : 0, ch->getRecvWarningFlag());
        }
        xsink->raiseException("SOCKET-TIMEOUT",
            "timed out after %dms waiting for HTTP chunk data", timeout_ms);
        return nullptr;
    }
    if (!has_value) {
        // the response was given up before its end was received, or another read has taken its error (qore#9828)
        if (ch->isCut() && raiseIfCut(*ch, xsink)) {
            return nullptr;
        }
        // Channel closed = EOF
        SafeLocker sl(msock->m);
        return takeStreamingEnd(*ch);
    }

    if (rv->getType() != NT_HASH) {
        // Skip non-hash values (recurse)
        return readStreamingChunk(*ch, timeout_ms, xsink);
    }
    QoreHashNode* h = rv->get<QoreHashNode>();

    // Check for error
    QoreValue err_val = h->getKeyValue("err");
    if (!err_val.isNullOrNothing()) {
        {
            SafeLocker sl(msock->m);
            clearStreamingChannel(*ch);
        }
        raiseStreamError(*h, xsink);
        return nullptr;
    }

    // the end of the response, which can come with its last body data, gives the trailer fields of the response, if
    // any; they are given by the read that reports the end of the body (qore#6811)
    QoreValue end_val = h->getKeyValue("end_stream");
    if (end_val.getAsBool()) {
        QoreValue tv = h->getKeyValue("trailers");
        if (tv.getType() == NT_HASH && !tv.get<const QoreHashNode>()->empty()) {
            SafeLocker sl(msock->m);
            if (streaming_recv_channel == *ch) {
                if (streaming_trailers) {
                    streaming_trailers->deref(xsink);
                }
                streaming_trailers = tv.get<QoreHashNode>()->hashRefSelf();
            }
        }
    }

    // Check for body data
    QoreValue body_val = h->getKeyValue("body");
    if (!body_val.isNullOrNothing()) {
        ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
        result->setKeyValue("body", body_val.refSelf(), xsink);
        return result.release();
    }

    // Check for end_stream
    if (!end_val.isNullOrNothing()) {
        ReferenceHolder<QoreHashNode> result(xsink);
        {
            SafeLocker sl(msock->m);
            result = takeStreamingEnd(*ch);  // EOF: empty, or with the trailer fields
        }
        // the trailer fields of a response that was given up after its end was received (qore#9828)
        QoreValue tv = h->getKeyValue("trailers");
        if (tv.getType() == NT_HASH && !tv.get<const QoreHashNode>()->empty()
                && result->getKeyValue("trailers").isNothing()) {
            result->setKeyValue("trailers", tv.refSelf(), xsink);
        }
        return result.release();
    }

    // Unknown message type — skip (recurse)
    return readStreamingChunk(*ch, timeout_ms, xsink);
}

void qore_httpclient_priv::raiseStreamError(const QoreHashNode& h, ExceptionSink* xsink) {
    std::string err_str = "HTTP-CLIENT-RECEIVE-ERROR";
    QoreValue err_val = h.getKeyValue("err");
    if (err_val.getType() == NT_STRING) {
        QoreStringValueHelper err(err_val);
        err_str = err->c_str();
    }
    QoreValue desc_val = h.getKeyValue("desc");
    std::string desc_str = "streaming request failed";
    if (desc_val.getType() == NT_STRING) {
        QoreStringValueHelper desc(desc_val);
        desc_str = desc->c_str();
    }
    xsink->raiseExceptionArg(err_str.c_str(), h.getKeyValue("arg").refSelf(), "%s", desc_str.c_str());
    // a cancellation of this thread that ended the stream first is reported as such
    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
}

bool qore_httpclient_priv::raiseIfCut(QoreChannel* channel, ExceptionSink* xsink) {
    {
        ReferenceHolder<QoreHashNode> failure(channel->refFailure(), xsink);
        if (failure) {
            raiseStreamError(**failure, xsink);
            return true;
        }
    }
    if (!channel->isGivenUp()) {
        return false;
    }
    xsink->raiseException("HTTPCLIENT-STREAM-CLOSED", "the streamed response was given up before its end was read: "
        "the client was disconnected, connected again or deleted, or another response took its place");
    qore_http_manager_ops::replaceErrorWithPendingCancel(*xsink);
    return true;
}

QoreHashNode* QoreHttpClientObject::readServerSentEventConnMgr(const QoreStringNode* content_encoding,
        int timeout_ms, int64 max_event_size, bool& eof, ExceptionSink* xsink) {
    eof = false;
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readServerSentEvent", xsink);
    if (*xsink) {
        return nullptr;
    }

    const char* alg = CompressionTransforms::getContentCodingAlgorithm(content_encoding
        ? content_encoding->c_str() : nullptr);
    // the stream is read from this channel only, also if another request of the client has put its own channel in its
    // place meanwhile (qore#9718); a stream that was given up raises an exception (qore#9828)
    ReferenceHolder<QoreChannel> ch(http_priv->refStreamingChannel(), xsink);
    if (!ch) {
        return nullptr;
    }
    while (true) {
        // process received data until an event is complete
        std::string event_text;
        {
            SafeLocker sl(priv->m);
            if (http_priv->streaming_recv_channel != *ch) {
                sl.unlock();
                eof = !qore_httpclient_priv::raiseIfCut(*ch, xsink);
                return nullptr;
            }
            int rc = http_priv->setupSseDecoder(alg, xsink);
            if (!rc) {
                rc = http_priv->processSseData(event_text, max_event_size, xsink);
            }
            if (rc < 0) {
                // the rest of the stream cannot be read, and the connection would otherwise keep receiving it into
                // the channel
                sl.unlock();
                http_priv->disconnectClient(false, *ch);
                return nullptr;
            }
            if (rc > 0) {
                sl.unlock();
                QoreString event_str(event_text.c_str(), event_text.size(), QCS_UTF8);
                ReferenceHolder<QoreHashNode> evt(parseSseEvent(xsink, event_str), xsink);
                // a block without a field is not an event, as no field of it was kept: the next event is read
                if (!*xsink && evt && evt->empty()) {
                    continue;
                }
                return evt.release();
            }
        }

        // Read more data from channel
        ReferenceHolder<QoreHashNode> chunk(http_priv->readStreamingChunk(*ch, timeout_ms, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
#ifdef DEBUG
        // tests let another request take the place of the response here (qore#9718)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamPartTaken);
#endif
        if (!chunk) {
            // the channel was closed while reading
            eof = true;
            return nullptr;
        }

        QoreValue body_val = chunk->getKeyValue("body");
        if (body_val.isNullOrNothing()) {
            // EOF: an event that did not end with an empty line is returned as it is
            std::string remaining;
            {
                SafeLocker sl(priv->m);
                // the data of another response is left for its own read
                if (!http_priv->streaming_recv_channel || http_priv->streaming_recv_channel == *ch) {
                    remaining = http_priv->sse_framer.take();
                }
            }
            if (!remaining.empty()) {
                QoreString event_str(remaining.c_str(), remaining.size(), QCS_UTF8);
                ReferenceHolder<QoreHashNode> evt(parseSseEvent(xsink, event_str), xsink);
                // a block without a field is not an event
                if (*xsink || !evt || !evt->empty()) {
                    return evt.release();
                }
            }
            eof = true;
            return nullptr;
        }

        const char* ptr = nullptr;
        size_t len = 0;
        // the body can be an inline short string, which has no node (issue #7038)
        QoreStringDataHelper body_str(body_val);
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* bin = body_val.get<const BinaryNode>();
            ptr = static_cast<const char*>(bin->getPtr());
            len = bin->size();
        } else if (body_str) {
            ptr = body_str.c_str();
            len = body_str.size();
        }
        if (len) {
            SafeLocker sl(priv->m);
            if (http_priv->streaming_recv_channel != *ch) {
                // the channel was closed while reading: the check at the beginning of the loop ends the read
                continue;
            }
            http_priv->sse_recv_buffer.append(ptr, len);
        }
    }
}

int64 QoreHttpClientObject::getMaxSseEventSize() const {
    SafeLocker sl(priv->m);
    return http_priv->max_response_body_size > 0 ? http_priv->max_response_body_size : DefaultMaxSseEventSize;
}

QoreHashNode* QoreHttpClientObject::readHTTPChunkedBodyConnMgr(int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readHTTPChunkedBody", xsink);
    if (*xsink) {
        return nullptr;
    }

    // only this channel is read, also if another request of the client has put its own channel in its place meanwhile
    // (qore#9718); the read of a response that was given up raises an exception (qore#9828)
    std::string content_type;
    ReferenceHolder<QoreChannel> ch(http_priv->refStreamingChannel(&content_type), xsink);
    if (!ch) {
        return nullptr;
    }

    // Drain all chunks, then decode them as a string by the rules shared by all HTTP clients
    // the body is received into memory, so it is limited like a body that is returned whole
    int64 max_size = getMaxResponseBodySize();
    SimpleRefHolder<BinaryNode> body(new BinaryNode);
    ReferenceHolder<QoreHashNode> trailers(xsink);
    while (true) {
        ReferenceHolder<QoreHashNode> chunk(http_priv->readStreamingChunk(*ch, timeout_ms, xsink), xsink);
        if (*xsink) {
#ifdef DEBUG
            // tests let another request take the place of the response here (qore#9718)
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamReadFailed);
#endif
            // the data received is read again by the next read, as a read that times out loses no data (qore#8991)
            SafeLocker sl(priv->m);
            http_priv->keepTimedOutStreamedBody(body, *ch, *xsink);
            return nullptr;
        }
#ifdef DEBUG
        // tests let another request take the place of the response here (qore#9718)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamPartTaken);
#endif
        if (!chunk) {
            break;
        }
        QoreValue body_val = chunk->getKeyValue("body");
        if (body_val.isNullOrNothing()) {
            // EOF; the trailer fields of the response, if any, are given with the body (qore#6811)
            QoreValue tv = chunk->getKeyValue("trailers");
            if (tv.getType() == NT_HASH) {
                trailers = tv.get<QoreHashNode>()->hashRefSelf();
            }
            break;
        }
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* bin = body_val.get<const BinaryNode>();
            body->append(bin->getPtr(), bin->size());
        } else if (body_val.getType() == NT_STRING) {
            QoreStringValueHelper str(body_val);
            body->append(str->c_str(), str->size());
        }
        if (max_size > 0 && static_cast<int64>(body->size()) > max_size) {
            xsink->raiseException("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", "the response body of at least %lld bytes "
                "exceeds the maximum response body size of %lld bytes", static_cast<long long>(body->size()),
                static_cast<long long>(max_size));
            // abandon the response, as the connection would otherwise keep receiving it into the channel
            http_priv->disconnectClient(false, *ch);
            return nullptr;
        }
    }

    // the body is returned as a string even if its media type is not text; such a body is given the assumed
    // encoding
    const QoreEncoding* assumed = http_priv->getAssumedHttpEncoding();
    QoreHttpBodyCharset charset = qore_get_http_body_charset(content_type.empty() ? nullptr : content_type.c_str(),
        body->getPtr(), body->size(), assumed);
    if (!charset.enc) {
        charset.enc = assumed;
        charset.bom_len = 0;
    }
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    result->setKeyValue("body", qore_http_body_string(charset, body->getPtr(), body->size()), xsink);
    if (trailers) {
        result->setKeyValue("trailers", trailers.release(), xsink);
    }
    return result.release();
}

QoreHashNode* QoreHttpClientObject::readHTTPChunkedBodyBinaryConnMgr(int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "readHTTPChunkedBodyBinary", xsink);
    if (*xsink) {
        return nullptr;
    }

    // see readHTTPChunkedBodyConnMgr() (qore#9718)
    ReferenceHolder<QoreChannel> ch(http_priv->refStreamingChannel(), xsink);
    if (!ch) {
        return nullptr;
    }

    // Drain all chunks into a binary node
    // the body is received into memory, so it is limited like a body that is returned whole
    int64 max_size = getMaxResponseBodySize();
    SimpleRefHolder<BinaryNode> body(new BinaryNode());
    ReferenceHolder<QoreHashNode> trailers(xsink);
    while (true) {
        ReferenceHolder<QoreHashNode> chunk(http_priv->readStreamingChunk(*ch, timeout_ms, xsink), xsink);
        if (*xsink) {
#ifdef DEBUG
            // tests let another request take the place of the response here (qore#9718)
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamReadFailed);
#endif
            // the data received is read again by the next read, as a read that times out loses no data (qore#8991)
            SafeLocker sl(priv->m);
            http_priv->keepTimedOutStreamedBody(body, *ch, *xsink);
            return nullptr;
        }
#ifdef DEBUG
        // tests let another request take the place of the response here (qore#9718)
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamPartTaken);
#endif
        if (!chunk) {
            break;
        }
        QoreValue body_val = chunk->getKeyValue("body");
        if (body_val.isNullOrNothing()) {
            // EOF; the trailer fields of the response, if any, are given with the body (qore#6811)
            QoreValue tv = chunk->getKeyValue("trailers");
            if (tv.getType() == NT_HASH) {
                trailers = tv.get<QoreHashNode>()->hashRefSelf();
            }
            break;
        }
        if (body_val.getType() == NT_BINARY) {
            const BinaryNode* bin = body_val.get<const BinaryNode>();
            body->append(bin->getPtr(), bin->size());
        } else if (body_val.getType() == NT_STRING) {
            QoreStringValueHelper str(body_val);
            body->append(str->c_str(), str->size());
        }
        if (max_size > 0 && static_cast<int64>(body->size()) > max_size) {
            xsink->raiseException("HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", "the response body of at least %lld bytes "
                "exceeds the maximum response body size of %lld bytes", static_cast<long long>(body->size()),
                static_cast<long long>(max_size));
            // abandon the response, as the connection would otherwise keep receiving it into the channel
            http_priv->disconnectClient(false, *ch);
            return nullptr;
        }
    }

    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    result->setKeyValue("body", body.release(), xsink);
    if (trailers) {
        result->setKeyValue("trailers", trailers.release(), xsink);
    }
    return result.release();
}

QoreHashNode* QoreHttpClientObject::sendAndStream(const char* meth, const char* new_path, const QoreHashNode* headers,
        const void* data, unsigned size, QoreHashNode* info, ExceptionSink* xsink) {
    // streaming=true means don't read the body, leave it on the socket for streaming
    return http_priv->send_internal(xsink, "sendAndStream", meth, new_path, headers, nullptr, data, size, nullptr,
        false, info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, true);
}

bool QoreHttpClientObject::hasStreamingChannel() const {
    SafeLocker sl(priv->m);
    return http_priv->streaming_recv_channel != nullptr
        || http_priv->hasSseData();
}

bool QoreHttpClientObject::isDataAvailable(int timeout_ms, ExceptionSink* xsink) const {
    SocketSyncPoll::assertNotOnIoThread("HTTPClient", "isDataAvailable", xsink);
    if (*xsink) {
        return false;
    }

    QoreChannel* ch_raw = nullptr;
    {
        SafeLocker sl(priv->m);
        // Consider buffered SSE text as immediately-pending — matches
        // readServerSentEventConnMgr which drains this buffer first.
        if (http_priv->hasSseData()) {
            return true;
        }
        // the next read returns this data at once (qore#8991, qore#9718)
        if (http_priv->streaming_pending_body) {
            return true;
        }
        if (http_priv->streaming_recv_channel) {
            ch_raw = http_priv->streaming_recv_channel;
            ch_raw->ref();
        }
    }
    if (ch_raw) {
        ReferenceHolder<QoreChannel> ch(ch_raw, xsink);
        // Non-destructive wait on the channel: blocks up to timeout_ms
        // for the channel to become non-empty or closed.  Returning true
        // on "closed" is correct — the caller's next readHTTPChunk /
        // readServerSentEvent will see EOF and unwind its loop.  Without
        // the wait, a busy caller (e.g. ServerSentEventClient::eventLoop)
        // would burn CPU polling size() instead of blocking like the
        // legacy msock path did.
        return ch->waitReadable(timeout_ms, xsink);
    }
    // No streaming channel: delegate to the Socket method, which executes its
    // readiness poll through the async I/O controller.
    return const_cast<QoreHttpClientObject*>(this)->QoreSocketObject::isDataAvailable(xsink, timeout_ms);
}

QoreHashNode* QoreHttpClientObject::sendAndStream(const char* meth, const char* new_path, const QoreHashNode* headers,
        const QoreStringNode& body, QoreHashNode* info, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return nullptr;
    }
    // streaming=true means don't read the body, leave it on the socket for streaming
    return http_priv->send_internal(xsink, "sendAndStream", meth, new_path, headers, *tstr, tstr->c_str(), tstr->size(),
        nullptr, false, info, 0, nullptr, nullptr, nullptr, nullptr, 0, nullptr, true);
}

QoreHashNode* QoreHttpClientObject::sendWithSendCallback(const char* meth, const char* mpath,
        const QoreHashNode* headers, const ResolvedCallReferenceNode* send_callback, bool getbody, QoreHashNode* info,
        int timeout_ms, ExceptionSink* xsink) {
    return http_priv->send_internal(xsink, "sendWithSendCallback", meth, mpath, headers, nullptr, nullptr, 0,
        send_callback, getbody, info, timeout_ms, nullptr);
}

void QoreHttpClientObject::sendWithRecvCallback(const char* meth, const char* mpath, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, ExceptionSink* xsink) {
    // send_internal returns a QoreHashNode* that the recv-callback path
    // discards — the callback already consumed the response.  Wrap in
    // ReferenceHolder so the hash (and its transitively-owned header /
    // body values) is deref'd on return instead of leaking.
    ReferenceHolder<QoreHashNode> rv(
        http_priv->send_internal(xsink, "sendWithRecvCallback", meth, mpath, headers,
            nullptr, data, size, nullptr,
            getbody, info, timeout_ms, recv_callback, obj),
        xsink);
}

void QoreHttpClientObject::sendWithRecvCallback(const char* meth, const char* mpath, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return;
    }
    // See comment in the other overload — wrap the unused return to avoid
    // leaking the response hash.
    ReferenceHolder<QoreHashNode> rv(
        http_priv->send_internal(xsink, "sendWithRecvCallback", meth, mpath, headers,
            *tstr, tstr->c_str(), tstr->size(),
            nullptr, getbody, info, timeout_ms, recv_callback, obj),
        xsink);
}

void QoreHttpClientObject::sendWithRecvCallback(const char* meth, const char* mpath, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, bool pre_encoded, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(
        http_priv->send_internal(xsink, "sendWithRecvCallback", meth, mpath, headers,
            nullptr, data, size, nullptr, getbody, info, timeout_ms, recv_callback, obj, nullptr, nullptr, 0,
            nullptr, false, nullptr, pre_encoded ? 1 : 0),
        xsink);
}

void QoreHttpClientObject::sendWithRecvCallback(const char* meth, const char* mpath, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, bool pre_encoded, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return;
    }
    ReferenceHolder<QoreHashNode> rv(
        http_priv->send_internal(xsink, "sendWithRecvCallback", meth, mpath, headers,
            *tstr, tstr->c_str(), tstr->size(), nullptr, getbody, info, timeout_ms, recv_callback, obj, nullptr,
            nullptr, 0, nullptr, false, nullptr, pre_encoded ? 1 : 0),
        xsink);
}

void QoreHttpClientObject::sendWithOutputStream(const char* meth, const char* mpath, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream *os, ExceptionSink* xsink) {
    // send_internal may return a response hash via conn_mgr; deref it since
    // this method returns void and the caller doesn't need the hash.
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithOutputStream", meth, mpath, headers,
        nullptr, data, size, nullptr, getbody, info, timeout_ms, recv_callback, obj, os), xsink);
}

void QoreHttpClientObject::sendWithOutputStream(const char* meth, const char* mpath, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream *os, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return;
    }
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithOutputStream", meth, mpath, headers,
        *tstr, tstr->c_str(), tstr->size(), nullptr, getbody, info, timeout_ms, recv_callback, obj, os), xsink);
}

void QoreHttpClientObject::sendWithOutputStream(const char* meth, const char* mpath, const QoreHashNode* headers,
        const void* data, unsigned size, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream* os, bool pre_encoded,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithOutputStream", meth, mpath, headers,
        nullptr, data, size, nullptr, getbody, info, timeout_ms, recv_callback, obj, os, nullptr, 0, nullptr,
        false, nullptr, pre_encoded ? 1 : 0), xsink);
}

void QoreHttpClientObject::sendWithOutputStream(const char* meth, const char* mpath, const QoreHashNode* headers,
        const QoreStringNode& body, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, OutputStream* os, bool pre_encoded,
        ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return;
    }
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithOutputStream", meth, mpath, headers,
        *tstr, tstr->c_str(), tstr->size(), nullptr, getbody, info, timeout_ms, recv_callback, obj, os, nullptr, 0,
        nullptr, false, nullptr, pre_encoded ? 1 : 0), xsink);
}

void QoreHttpClientObject::sendChunked(const char* meth, const char* mpath, const QoreHashNode* headers, bool getbody,
        QoreHashNode* info, int timeout_ms, const ResolvedCallReferenceNode* recv_callback, QoreObject* obj,
        OutputStream *os, InputStream* is, size_t max_chunk_size, const ResolvedCallReferenceNode* trailer_callback, ExceptionSink* xsink) {
    assert(max_chunk_size);
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithOutputStream", meth, mpath, headers,
        nullptr, nullptr, 0, nullptr, getbody, info, timeout_ms, recv_callback, obj, os, is, max_chunk_size,
        trailer_callback), xsink);
}

void QoreHttpClientObject::sendWithCallbacks(const char* meth, const char* mpath, const QoreHashNode* headers,
        const ResolvedCallReferenceNode* send_callback, bool getbody, QoreHashNode* info, int timeout_ms,
        const ResolvedCallReferenceNode* recv_callback, QoreObject* obj, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(http_priv->send_internal(xsink, "sendWithCallbacks", meth, mpath, headers,
        nullptr, nullptr, 0, send_callback, getbody, info, timeout_ms, recv_callback, obj), xsink);
}

// returns *string
// @since Qore 0.8.12: do not send getbody = true which only works with completely broken HTTP servers and small messages and causes deadlocks on correct HTTP servers
AbstractQoreNode* QoreHttpClientObject::get(const char* new_path, const QoreHashNode* headers, QoreHashNode* info,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> ans(http_priv->send_internal(xsink, "get", "GET", new_path, headers, nullptr,
        nullptr, 0, nullptr, false, info, 0), xsink);
    if (!ans) {
        return nullptr;
    }
    return ans->takeKeyValue("body").getInternalNode();
}

QoreHashNode* QoreHttpClientObject::head(const char* new_path, const QoreHashNode* headers, QoreHashNode* info,
        ExceptionSink* xsink) {
   return http_priv->send_internal(xsink, "head", "HEAD", new_path, headers, nullptr, nullptr, 0, nullptr, false,
    info, 0);
}

// returns *string
// @since Qore 0.8.12: do not send getbody = true which only works with completely broken HTTP servers and small messages and causes deadlocks on correct HTTP servers
AbstractQoreNode* QoreHttpClientObject::post(const char* new_path, const QoreHashNode* headers, const void* data,
        unsigned size, QoreHashNode* info, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> ans(http_priv->send_internal(xsink, "post", "POST", new_path, headers, nullptr,
        data, size, nullptr, false, info, 0), xsink);
    if (!ans) {
        return nullptr;
    }
    return ans->takeKeyValue("body").getInternalNode();
}

// returns *string
// @since Qore 0.9.4: do not send getbody = true which only works with completely broken HTTP servers and small messages and causes deadlocks on correct HTTP servers
AbstractQoreNode* QoreHttpClientObject::post(const char* new_path, const QoreHashNode* headers,
        const QoreStringNode& body, QoreHashNode* info, ExceptionSink* xsink) {
    const QoreEncoding* enc = http_priv->getEncoding();
    QoreStringNodeValueHelper tstr(&body, enc, xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> ans(http_priv->send_internal(xsink, "post", "POST", new_path, headers, *tstr,
        tstr->c_str(), tstr->size(), nullptr, false, info, 0), xsink);
    if (!ans) {
        return nullptr;
    }
    return ans->takeKeyValue("body").getInternalNode();
}

void QoreHttpClientObject::addProtocol(const char* prot, int new_port, bool new_ssl) {
    AutoLocker al(priv->m);
    http_priv->addProtocolUnlocked(prot, make_protocol(new_port, new_ssl));
}

void QoreHttpClientObject::setMaxRedirects(int max) {
    AutoLocker al(priv->m);
    http_priv->max_redirects = max;
}

int QoreHttpClientObject::getMaxRedirects() const {
    AutoLocker al(priv->m);
    return http_priv->max_redirects;
}

void QoreHttpClientObject::setMaxResponseBodySize(int64 size, ExceptionSink* xsink) {
    if (size < 0) {
        xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the maximum response body size must not be negative "
            "(value passed: %lld)", (long long)size);
        return;
    }
    AutoLocker al(priv->m);
    if (http_priv->setMaxResponseBodySizeUnlocked(size)) {
        http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9664)
    }
}

void QoreHttpClientObject::limitMaxResponseBodySize(int64 limit, ExceptionSink* xsink) {
    if (limit <= 0) {
        xsink->raiseException("HTTP-CLIENT-OPTION-ERROR", "the limit of the maximum response body size must be "
            "positive (value passed: %lld)", (long long)limit);
        return;
    }
    AutoLocker al(priv->m);
    if (http_priv->limitMaxResponseBodySizeUnlocked(limit)) {
        http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel);
    }
}

int64 QoreHttpClientObject::getMaxResponseBodySizeLimit() const {
    AutoLocker al(priv->m);
    return http_priv->max_response_body_size_limit;
}

int64 QoreHttpClientObject::getMaxResponseBodySize() const {
    AutoLocker al(priv->m);
    return http_priv->max_response_body_size;
}

void QoreHttpClientObject::setDefaultHeaderValue(const char* header, const char* val) {
    AutoLocker al(priv->m);
    http_priv->setDefaultHeaderUnlocked(header, val);
}

void QoreHttpClientObject::addDefaultHeaders(const QoreHashNode* hdr) {
    AutoLocker al(priv->m);
    auto next = http_priv->default_headers ? std::make_shared<header_map_t>(*http_priv->default_headers)
        : std::make_shared<header_map_t>();
    ConstHashIterator i(hdr);
    while (i.next()) {
        QoreStringValueHelper str(i.get());
        (*next)[i.getKey()] = str->c_str();
    }
    http_priv->default_headers = std::move(next);
}

QoreHashNode* QoreHttpClientObject::getDefaultHeaders() const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(stringTypeInfo), nullptr);
    qore_hash_private* h = qore_hash_private::get(**rv);

    AutoLocker al(priv->m);
    if (http_priv->default_headers) {
        for (const auto& i : *http_priv->default_headers) {
            h->setKeyValueIntern(i.first.c_str(), new QoreStringNode(i.second));
        }
    }

    return rv.release();
}

void QoreHttpClientObject::setEventQueue(Queue *cbq, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    http_priv->setEventQueueUnlocked(xsink, cbq, QoreValue(), false);
}

void QoreHttpClientObject::setEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    AutoLocker al(priv->m);
    http_priv->setEventQueueUnlocked(xsink, q, arg, with_data);
}

#ifdef DEBUG
//! the connection whose stream dbg_http_client_stream_hold() holds (referenced), and the lock that protects it
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_stream_hold_m_storage;
static std::mutex& dbg_stream_hold_m = dbg_stream_hold_m_storage.value;
static HttpClientConnectionBase* dbg_stream_hold_conn = nullptr;

int64 qore_http_client_object_ops::dbgStreamHoldImpl(QoreHttpClientObject* b, int64 action, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> l(dbg_stream_hold_m);
    if (action > 0) {
        if (dbg_stream_hold_conn) {
            xsink->raiseException("DBG-ARGUMENT-ERROR", "dbg_http_client_stream_hold(): a stream is held already");
            return -1;
        }
        con_info target;
        std::shared_ptr<HttpClientConnectionManagerBase> mgr;
        {
            AutoLocker al(b->priv->m);
            ClientUrlSnapshot snap = b->http_priv->snapshotClientUrlUnlocked();
            target = snap.conn;
            mgr = b->http_priv->getConnMgr(snap, xsink, true);
        }
        if (*xsink || !mgr) {
            return -1;
        }
        HttpClientConnectionBase* conn = mgr->acquireConnectionAsyncRef(target.ssl ? "https" : "http",
            target.host.c_str(), target.port, xsink);
        if (!conn || *xsink) {
            return -1;
        }
        dbg_stream_hold_conn = conn;
        return conn->getPendingStreamCount();
    }
    if (!dbg_stream_hold_conn) {
        return -1;
    }
    if (action < 0) {
        HttpClientConnectionBase* conn = dbg_stream_hold_conn;
        dbg_stream_hold_conn = nullptr;
        conn->releaseStreamReservation();
        int64 rv = conn->getPendingStreamCount();
        conn->deref(xsink);
        return rv;
    }
    return dbg_stream_hold_conn->getPendingStreamCount();
}

const void* qore_http_client_object_ops::dbgPinnedPollOpKeyImpl(const QoreHttpClientObject* b) {
    std::shared_ptr<HttpConnectionPin> pin;
    {
        AutoLocker al(b->priv->m);
        pin = b->http_priv->pin;
    }
    if (!pin) {
        return nullptr;
    }
    const HttpClientConnectionBase* conn = pin->get();
    switch (conn->getProtocol()) {
        case HttpClientProtocol::H1:
            return static_cast<const Http1ClientConnection*>(conn)->dbgPollOpKey();
        case HttpClientProtocol::H2:
            return static_cast<const Http2ClientConnection*>(conn)->dbgPollOpKey();
        case HttpClientProtocol::H3:
            return static_cast<const Http3ClientConnection*>(conn)->dbgPollOpKey();
        default:
            return nullptr;
    }
}

const void* qore_http_client_object_ops::dbgPinnedConnectionKeyImpl(const QoreHttpClientObject* b) {
    std::shared_ptr<HttpConnectionPin> pin;
    {
        AutoLocker al(b->priv->m);
        pin = b->http_priv->pin;
    }
    if (!pin) {
        return nullptr;
    }
    return static_cast<const AbstractHttpPollConnectionPriv*>(pin->get());
}
#endif

void qore_http_client_object_ops::cleanupImpl(QoreHttpClientObject* b, ExceptionSink* xsink) {
    qore_socket_private* close_priv = nullptr;
    std::shared_ptr<HttpClientConnectionManagerBase> old_mgr;
    // the managers derived from the client's (qore#9201, qore#9281)
    HttpDerivedConnMgrs old_xo_mgr;
    // released after the lock (qore#9677)
    std::shared_ptr<HttpConnectionPin> old_pin;
    {
        AutoLocker al(b->priv->m);
        close_priv = b->http_priv->disconnect_unlocked_prepare_close();
        old_pin = b->http_priv->takePinUnlocked();
        old_mgr = b->http_priv->resetConnMgr(old_xo_mgr);
        b->priv->invalidate();
    }
    // the client is released by its caller after this call (QoreHttpClientObject::deref()), so memory that cannot
    // be allocated in a step (std::bad_alloc) is raised in xsink, as qore_socket_private::cleanup() does, and the
    // steps after it are still made; the close of the socket completes before the event that it posts, for which
    // memory can fail, and a socket that is still open, as the memory failed before its close started, is closed by
    // its own cleanup below (qore_socket_private::closeForTeardown(); qore#8772)
    auto step = [xsink](const char* what, auto&& f) {
        try {
            f();
        } catch (const std::bad_alloc&) {
            qore_raise_allocation_failure(xsink, what);
        }
    };
    step("the close of an HTTP client's connections", [&old_mgr]() {
        qore_httpclient_priv::closeDetachedConnMgr(old_mgr);
    });
    step("the close of an HTTP client's connections", [&old_xo_mgr]() {
        qore_httpclient_priv::closeDetachedXoConnMgr(old_xo_mgr);
    });
    // the managers that the client retired are closed with it (qore#7741)
    step("the close of an HTTP client's connections", [b]() {
        b->http_priv->closeRetiredConnMgrs();
    });
    step("the close of an HTTP client's socket", [close_priv]() {
        qore_httpclient_priv::closeReferencedSocket(close_priv);
    });
    b->http_priv->getEventSink()->clear(xsink);
    b->http_priv->getEventSink()->clearWarningQueue(xsink);
    b->priv->socket->cleanup(xsink);
}

void qore_http_client_object_ops::closeConnectionsImpl(QoreHttpClientObject* b) {
    b->http_priv->disconnectClient(false);
}

void qore_http_client_object_ops::addSensitiveHeadersImpl(QoreHttpClientObject* b, const QoreListNode* names,
        ExceptionSink* xsink) {
    if (!names) {
        return;
    }
    std::vector<std::string> parsed;
    if (qore_httpclient_priv::parseSensitiveHeaders(QoreValue(const_cast<QoreListNode*>(names)), parsed, xsink)) {
        return;
    }
    b->http_priv->addSensitiveHeaderNames(parsed);
}

QoreHashNode* qore_http_client_object_ops::getConfigImpl(const QoreHttpClientObject* b, const QoreObject* receiver) {
    AutoLocker al(b->priv->m);
    return b->http_priv->getConfig(*b->priv, receiver);
}

QoreSSLTrustStore* qore_http_client_object_ops::getCaTrustStore(ExceptionSink* xsink) const {
    std::string ca_file, ca_path;
    {
        AutoLocker al(b->priv->m);
        const qore_socket_private& sock = *qore_socket_private::get(*b->priv->socket);
        if (QoreSSLTrustStore* ts = sock.getEffectiveTrustStore()) {
            ts->ref();
            return ts;
        }
        ca_file = sock.ssl_ca_file;
        ca_path = sock.ssl_ca_path;
    }
    if (ca_file.empty() && ca_path.empty()) {
        return nullptr;
    }
    // the files are read without the lock; the locations were checked for the code that gave them to the client
    // (locations given under a sandbox policy were read then: the client has the trust store made from them)
    ExceptionSink read_sink;
    QoreSSLTrustStore* ts = QoreSSLTrustStore::fromCaLocations(ca_file.empty() ? nullptr : ca_file.c_str(),
        ca_path.empty() ? nullptr : ca_path.c_str(), &read_sink, false);
    if (!ts) {
        read_sink.clear();
        // the calling code may have borrowed the client: it is not told the locations
        xsink->raiseException("SSLTRUSTSTORE-ERROR", "the CA certificates of the HTTP client (options \"ssl_ca_file\" "
            "and \"ssl_ca_path\") cannot be read");
    }
    return ts;
}

bool qore_http_client_object_ops::getOriginTlsCredentials(QoreSSLCertificate*& out_cert,
        QoreSSLPrivateKey*& out_key, QoreListNode*& out_origins) const {
    AutoLocker al(b->priv->m);
    const my_socket_priv& msock = *b->priv;
    QoreSSLCertificate* raw_cert = (msock.opaque_cert && b->http_priv->owned_cert)
        ? const_cast<QoreSSLCertificate*>(*b->http_priv->owned_cert) : nullptr;
    QoreSSLPrivateKey* raw_key = (msock.opaque_key && b->http_priv->owned_key)
        ? const_cast<QoreSSLPrivateKey*>(*b->http_priv->owned_key) : nullptr;
    if (!raw_cert && !raw_key) {
        return false;
    }
    SimpleRefHolder<QoreSSLCertificate> cert;
    if (raw_cert) {
        raw_cert->ref();
        cert = raw_cert;
    }
    SimpleRefHolder<QoreSSLPrivateKey> key;
    if (raw_key) {
        raw_key->ref();
        key = raw_key;
    }
    ReferenceHolder<QoreListNode> origins(new QoreListNode(stringTypeInfo), nullptr);
    if (b->http_priv->owned_origin && b->http_priv->owned_origin->has_url()) {
        origins->push(b->http_priv->owned_origin->get_own_url(0), nullptr);
    }
    for (const auto& origin : b->http_priv->additional_credential_origins) {
        if (origin.has_url()) {
            origins->push(origin.get_own_url(0), nullptr);
        }
    }
    out_cert = cert.release();
    out_key = key.release();
    out_origins = origins.release();
    return true;
}

QoreListNode* qore_http_client_object_ops::getSensitiveHeadersImpl(const QoreHttpClientObject* b) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    http_sensitive_header_set_t sh_set = b->http_priv->copySensitiveHeaders();
    if (sh_set) {
        for (const std::string& name : *sh_set) {
            rv->push(new QoreStringNode(name), nullptr);
        }
    }
    return rv.release();
}

void QoreHttpClientObject::lock() {
    priv->m.lock();
}

void QoreHttpClientObject::unlock() {
    priv->m.unlock();
}

int QoreHttpClientObject::setNoDelay(bool nd) {
    return http_priv->setNoDelay(nd);
}

bool QoreHttpClientObject::getNoDelay() const {
    return http_priv->getNoDelay();
}

bool QoreHttpClientObject::isConnected() const {
    QoreChannel* ch_raw = nullptr;
    {
        SafeLocker sl(priv->m);
        if (http_priv->streaming_recv_channel) {
            ch_raw = http_priv->streaming_recv_channel;
            ch_raw->ref();
        }
    }
    if (ch_raw) {
        ExceptionSink xsink;
        ReferenceHolder<QoreChannel> ch(ch_raw, &xsink);
        return !ch->isClosed();
    }
    if (http_priv->msock->socket->isOpen()) {
        return true;
    }
    // Filters closed-but-not-yet-evicted conns to avoid the async eviction race.
    std::shared_ptr<HttpClientConnectionManagerBase> mgr = http_priv->getConnMgrIfPresent();
    return mgr && mgr->getOpenPoolSize() > 0;
}

bool QoreHttpClientObject::isOpen() const {
    return isConnected();
}

void QoreHttpClientObject::setUserPassword(const char* user, const char* pass) {
    http_priv->setUserPassword(user, pass);
}

void QoreHttpClientObject::clearUserPassword() {
    http_priv->clearUserPassword();
}

void QoreHttpClientObject::setProxyUserPassword(const char* user, const char* pass) {
    http_priv->setProxyUserPassword(user, pass);
}

void QoreHttpClientObject::clearProxyUserPassword() {
    http_priv->clearProxyUserPassword();
}

void QoreHttpClientObject::setPersistent(ExceptionSink* xsink) {
    return http_priv->setPersistent(xsink);
}

void QoreHttpClientObject::clearPersistent() {
    return http_priv->clearPersistent();
}

bool QoreHttpClientObject::isPersistent() const {
    // setPersistent(), clearPersistent(), disconnect and setURL() write the count under the client's lock (qore#9516)
    AutoLocker al(priv->m);
    return http_priv->persistent_count ? true : false;
}

unsigned QoreHttpClientObject::getPersistentCount() const {
    AutoLocker al(priv->m);
    return http_priv->persistent_count;
}

void QoreHttpClientObject::clearWarningQueue(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    priv->socket->clearWarningQueue(xsink);
    if (http_priv && http_priv->getEventSink()) {
        http_priv->getEventSink()->clearWarningQueue(xsink);
    }
}

void QoreHttpClientObject::setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq,
        QoreValue arg, int64 min_ms) {
    AutoLocker al(priv->m);
    ReferenceHolder<Queue> qref(wq ? wq->queueRefSelf() : nullptr, xsink);
    ValueHolder aref(arg.refSelf(), xsink);
    priv->socket->setWarningQueue(xsink, warning_ms, warning_bs, wq, arg, min_ms);
    if (!*xsink && http_priv && http_priv->getEventSink()) {
        http_priv->getEventSink()->setWarningQueue(xsink, warning_ms, warning_bs, qref.release(), aref.release(),
            min_ms);
    }
}

QoreHashNode* QoreHttpClientObject::getUsageInfo() const {
    AutoLocker al(priv->m);
    QoreHashNode* h = priv->socket->getUsageInfo();
    if (h && http_priv && http_priv->getEventSink()) {
        http_priv->getEventSink()->addUsageInfo(*h);
    }
    return h;
}

void QoreHttpClientObject::clearStats() {
    AutoLocker al(priv->m);
    priv->socket->clearStats();
    if (http_priv && http_priv->getEventSink()) {
        http_priv->getEventSink()->clearStats();
    }
}

bool QoreHttpClientObject::setEncodingPassthru(bool set) {
    return http_priv->setEncodingPassthru(set);
}

bool QoreHttpClientObject::getEncodingPassthru() const {
    return http_priv->getEncodingPassthru();
}

void QoreHttpClientObject::setHttpFieldsAtTopLevel(bool set) {
    http_priv->setHttpFieldsAtTopLevel(set);
}

bool QoreHttpClientObject::getHttpFieldsAtTopLevel() const {
    return http_priv->getHttpFieldsAtTopLevel();
}

bool QoreHttpClientObject::setErrorPassthru(bool set) {
    return http_priv->setErrorPassthru(set);
}

bool QoreHttpClientObject::getErrorPassthru() const {
    return http_priv->getErrorPassthru();
}

bool QoreHttpClientObject::setRedirectPassthru(bool set) {
    return http_priv->setRedirectPassthru(set);
}

bool QoreHttpClientObject::getRedirectPassthru() const {
    return http_priv->getRedirectPassthru();
}

QoreStringNode* QoreHttpClientObject::getHostHeaderValue() const {
    return http_priv->getHostHeaderValue();
}

void QoreHttpClientObject::setAssumedEncoding(const char* enc) {
    AutoLocker al(priv->m);
    qore_socket_private::get(*priv->socket)->setAssumedEncoding(enc);
    http_priv->settings_gen.fetch_add(1, std::memory_order_acq_rel); // (qore#9674)
}

#ifdef DEBUG
DLLLOCAL int64 qore_http_client_debug_stale_conn_mgr_count(QoreObject* obj, ExceptionSink* xsink) {
    PrivateDataRefHolder<QoreHttpClientObject> client(obj, CID_HTTPCLIENT, xsink);
    if (!client) {
        if (!*xsink) {
            xsink->raiseException("DBG-ARGUMENT-ERROR", "dbg_http_client_stale_conn_mgr_count(): expected HTTPClient");
        }
        return -1;
    }
    return static_cast<int64>(qore_httpclient_priv::get(**client)->debugGetStaleConnMgrCount());
}
#endif

QoreStringNode* QoreHttpClientObject::getAssumedEncoding() const {
    AutoLocker al(priv->m);
    return new QoreStringNode(qore_socket_private::get(*priv->socket)->getAssumedEncoding());
}

bool QoreHttpClientObject::setPreEncodedUrls(bool set) {
    AutoLocker al(priv->m);
    bool rv = http_priv->pre_encoded_urls;
    if (rv != set) {
        http_priv->pre_encoded_urls = set;
    }
    return rv;
}

bool QoreHttpClientObject::getPreEncodedUrls() const {
    AutoLocker al(priv->m);
    return http_priv->pre_encoded_urls;
}

QoreHashNode* QoreHttpClientObject::getConfig() const {
    AutoLocker al(priv->m);
    return http_priv->getConfig(*priv);
}
