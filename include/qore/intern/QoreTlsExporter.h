/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTlsExporter.h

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

#ifndef _QORE_INTERN_QORETLSEXPORTER_H

#define _QORE_INTERN_QORETLSEXPORTER_H

#include <qore/common.h>

#include <openssl/ssl.h>

#include <cstddef>
#include <cstdint>
#include <string>

class BinaryNode;
class ExceptionSink;
class QoreStringNode;

//! The largest exporter value that can be requested, in bytes (qore#9152)
constexpr size_t QORE_TLS_EXPORTER_MAX_LENGTH = 1024;

//! The longest label of an exporter value, in bytes (qore#9152)
/** A TLS 1.3 exporter uses the label in an HKDF label, whose label field ("tls13 " and the label) holds at most 255
    bytes (RFC 8446 section 7.1)
*/
constexpr size_t QORE_TLS_EXPORTER_MAX_LABEL = 249;

//! The longest context of an exporter value, in bytes (RFC 5705 section 4: the context length is a 16-bit value)
constexpr size_t QORE_TLS_EXPORTER_MAX_CONTEXT = 65535;

//! The arguments of a TLS exporter value (RFC 5705, RFC 8446 section 7.5; qore#9152)
struct QoreTlsExporterArgs {
    //! the label: printable ASCII, not one of the labels that TLS uses itself
    std::string label;
    //! the number of bytes of the value
    size_t length = 0;
    //! true if a context was given (TLS 1.2 tells a missing context from an empty one; TLS 1.3 does not)
    bool has_context = false;
    //! the context
    std::string context;

    //! Checks the arguments and sets them
    /** @param mname the name of the method, for exceptions
        @param label the label
        @param length the number of bytes of the value
        @param context the context, if any
        @param xsink for the exception if the arguments are invalid

        @return 0 for OK, -1 if the arguments are invalid (TLS-EXPORTER-ARG-ERROR raised)
    */
    DLLLOCAL int set(const char* mname, const QoreStringNode* label, int64_t length, const BinaryNode* context,
            ExceptionSink* xsink);
};

//! Returns the exporter value of a TLS connection
/** The connection must have completed its handshake and use TLS 1.3, or an earlier version of TLS with the extended
    master secret (RFC 7627), without which an exporter value does not identify the connection: another connection
    can be made to have the same master secret (RFC 7627 section 1).

    With TLS 1.2 and earlier, RFC 9266 does not define the tls-exporter channel binding for a connection that can be
    renegotiated, and a renegotiation would change the values: a connection that was renegotiated is refused, as is
    a server connection that accepts renegotiations that the client starts (SSL_OP_ALLOW_CLIENT_RENEGOTIATION, which
    the OpenSSL configuration can set, without SSL_OP_NO_RENEGOTIATION), as OpenSSL does not count those; once a value
    is given, this function sets SSL_OP_NO_RENEGOTIATION on the connection, so that its values cannot change.  It
    must therefore run where the I/O of the connection runs (the I/O thread of the socket, or the thread that holds
    the socket for a synchronous operation).

    @param ssl the TLS connection, if any
    @param args the arguments, checked with QoreTlsExporterArgs::set()
    @param mname the name of the method, for exceptions
    @param xsink for the exception if the value cannot be returned

    @return the value, or nullptr if it cannot be returned (TLS-EXPORTER-ERROR raised)
*/
DLLLOCAL BinaryNode* qore_tls_export_keying_material(SSL* ssl, const QoreTlsExporterArgs& args, const char* mname,
        ExceptionSink* xsink);

#endif
