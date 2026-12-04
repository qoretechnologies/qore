/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreOpenSSLErrorScope.h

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

#ifndef _QORE_OPENSSL_ERROR_SCOPE_H

#define _QORE_OPENSSL_ERROR_SCOPE_H

#include <qore/common.h>
#include <openssl/err.h>

//! RAII guard that scopes OpenSSL errors pushed during an operation (qore#8271)
/** Sets a mark on the current thread's OpenSSL error queue on construction and pops back to that
    mark on destruction, preserving any pre-existing errors while unconditionally discarding every
    error pushed inside the scope (across early returns, retry paths, or C++ exceptions).

    Use for OpenSSL call sites that do not read or report error strings from the OpenSSL error queue.

    @note A nested @c ERR_clear_error() (or @ref QoreOpenSSLErrorClearer) inside this scope wipes the
    mark along with all earlier errors on the queue, so the enclosing @c ERR_pop_to_mark() has no
    mark to pop back to and cannot preserve pre-existing errors across a nested clear.
*/
class QoreOpenSSLErrorScope {
public:
    DLLLOCAL QoreOpenSSLErrorScope() {
        ERR_set_mark();
    }

    DLLLOCAL ~QoreOpenSSLErrorScope() {
        ERR_pop_to_mark();
    }

    QoreOpenSSLErrorScope(const QoreOpenSSLErrorScope&) = delete;
    QoreOpenSSLErrorScope& operator=(const QoreOpenSSLErrorScope&) = delete;
};

//! RAII guard for OpenSSL call sites that read and report OpenSSL error strings (qore#8271)
/** Clears any stale errors on construction so the call reports only its own error, and drains any
    remaining errors on destruction (OpenSSL frequently queues multiple errors for a single failure)
    across all return paths and C++ exceptions.
*/
class QoreOpenSSLErrorClearer {
public:
    DLLLOCAL QoreOpenSSLErrorClearer() {
        if (ERR_peek_error()) {
            ERR_clear_error();
        }
    }

    DLLLOCAL ~QoreOpenSSLErrorClearer() {
        if (ERR_peek_error()) {
            ERR_clear_error();
        }
    }

    QoreOpenSSLErrorClearer(const QoreOpenSSLErrorClearer&) = delete;
    QoreOpenSSLErrorClearer& operator=(const QoreOpenSSLErrorClearer&) = delete;
};

#endif // _QORE_OPENSSL_ERROR_SCOPE_H
