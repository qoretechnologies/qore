/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSSLBase.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 David Nichols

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

#ifndef _QORE_QORESSLBASE_H

#define _QORE_QORESSLBASE_H

#include <qore/common.h>

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

class QoreHashNode;
class DateTimeNode;
class QoreStringNode;

//! offers static functions to help with translating openssl data structures to Qore data structures
class QoreSSLBase {
public:
    DLLEXPORT static QoreHashNode* X509_NAME_to_hash(X509_NAME* n);
    //! Converts an ASN.1 UTCTime or GeneralizedTime to an absolute UTC date
    /** @param t the ASN.1 time to convert; not modified
        @return a date owned by the caller, or nullptr for a null, invalid, or unconvertible time
        @note The exported signature is retained for binary compatibility.
    */
    DLLEXPORT static DateTimeNode* ASN1_TIME_to_DateTime(ASN1_STRING* t);
    DLLEXPORT static QoreStringNode* ASN1_OBJECT_to_QoreStringNode(ASN1_OBJECT* o);
};

#endif // _QORE_CLASS_SSLBASE_H
