/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_SSLCertificate.h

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

#ifndef _QORE_CLASS_SSLCERTIFICATE_H

#define _QORE_CLASS_SSLCERTIFICATE_H

DLLEXPORT extern qore_classid_t CID_SSLCERTIFICATE;
DLLEXPORT extern QoreClass* QC_SSLCERTIFICATE;
DLLLOCAL QoreClass* initSSLCertificateClass(QoreNamespace& ns);
DLLLOCAL void preinitSSLCertificateClass();
DLLLOCAL X509* qore_create_certificate(EVP_PKEY* key, const QoreHashNode* opts, ExceptionSink* xsink);
DLLLOCAL TypedHashDecl* init_hashdecl_SSLCertificateOptions(QoreNamespace& ns);
DLLLOCAL extern const TypedHashDecl* hashdeclSSLCertificateOptions;

#include <qore/QoreSSLCertificate.h>
#include "qore/intern/QoreOpenSSLErrorScope.h"

#include <vector>

struct qore_sslcert_private {
    X509* cert;
    typedef std::vector<X509*> certvec_t;
    certvec_t chain;

    DLLLOCAL qore_sslcert_private(X509* c) : cert(c) {
    }

    DLLLOCAL ~qore_sslcert_private() {
        if (cert) {
            X509_free(cert);
        }
        for (auto& i : chain) {
            X509_free(i);
        }
    }

    DLLLOCAL void addCert(X509* cert) {
        chain.push_back(cert);
    }

    DLLLOCAL ASN1_OBJECT* getAlgorithm() {
        return OBJ_nid2obj(X509_get_signature_nid(cert));
    }

    DLLLOCAL BinaryNode* getBinary() {
        const ASN1_BIT_STRING* sig;
        const X509_ALGOR* alg;
        X509_get0_signature(&sig, &alg, cert);
        SimpleRefHolder<BinaryNode> rv(new BinaryNode);
        // ASN1_STRING is opaque in OpenSSL 4
        rv->append(ASN1_STRING_get0_data(sig), ASN1_STRING_length(sig));
        return rv.release();
    }

    DLLLOCAL EVP_PKEY* getPublicKey() {
        return X509_get0_pubkey(cert);
    }

    DLLLOCAL QoreStringNode* getPublicKeyAlgorithm() {
        QoreOpenSSLErrorScope err_scope;
        EVP_PKEY* pkey = getPublicKey();
        int nid;
        if (EVP_PKEY_get_default_digest_nid(pkey, &nid) <= 0) {
            return new QoreStringNode("unknown");
        }
        return QoreSSLBase::ASN1_OBJECT_to_QoreStringNode(OBJ_nid2obj(nid));
    }
};

#endif // _QORE_CLASS_SSLCERTIFICATE_H
