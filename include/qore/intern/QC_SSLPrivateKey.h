/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_SSLPrivateKey.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_CLASS_SSLPRIVATEKEY_H

#define _QORE_CLASS_SSLPRIVATEKEY_H

#include <qore/QoreSSLPrivateKey.h>

DLLEXPORT extern qore_classid_t CID_SSLPRIVATEKEY;
DLLEXPORT extern QoreClass* QC_SSLPRIVATEKEY;
DLLLOCAL QoreClass* initSSLPrivateKeyClass(QoreNamespace& ns);
DLLLOCAL void preinitSSLPrivateKeyClass();
DLLLOCAL TypedHashDecl* init_hashdecl_SSLKeyOptions(QoreNamespace& ns);
DLLLOCAL extern const TypedHashDecl* hashdeclSSLKeyOptions;

#endif // _QORE_CLASS_SSLPRIVATEKEY_H
