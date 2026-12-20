/*
    QoreSSLPrivateKey.h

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

#include <qore/Qore.h>
#include <qore/QoreSSLPrivateKey.h>
#include "qore/intern/QoreSSLIntern.h"
#include "qore/intern/QoreOpenSSLErrorScope.h"

#include <cerrno>
#include <string>

struct qore_sslpk_private {
    EVP_PKEY* pk = nullptr;

    DLLLOCAL qore_sslpk_private(EVP_PKEY* p) : pk(p) {
    }

    DLLLOCAL ~qore_sslpk_private() {
        if (pk) {
            EVP_PKEY_free(pk);
        }
    }
};

QoreSSLPrivateKey::QoreSSLPrivateKey(EVP_PKEY* p) : priv(new qore_sslpk_private(p)) {
}

QoreSSLPrivateKey::~QoreSSLPrivateKey() {
   delete priv;
}

QoreSSLPrivateKey::QoreSSLPrivateKey(const char* fn, const char* pp, ExceptionSink* xsink) : priv(new qore_sslpk_private(0)) {
    FILE* fp = qore_fopen_internal(fn, "r");
    if (!fp) {
        xsink->raiseErrnoException("SSLPRIVATEKEY-CONSTRUCTOR-ERROR", errno, "'%s'", fn);
        return;
    }
    QoreOpenSSLErrorScope err_scope;
    PEM_read_PrivateKey(fp, &priv->pk, 0, pp ? (void* )pp : (void* )"_none_");
    fclose(fp);
    if (!priv->pk) {
        xsink->raiseException("SSLPRIVATEKEY-CONSTRUCTOR-ERROR", "error parsing private key file '%s'", fn);
        return;
    }
}

QoreSSLPrivateKey::QoreSSLPrivateKey(const BinaryNode* bin, ExceptionSink* xsink) : priv(new qore_sslpk_private(0)) {
    QoreOpenSSLErrorClearer err_clearer;
    const unsigned char* p = (const unsigned char*)bin->getPtr();
    priv->pk = d2i_AutoPrivateKey(0, &p, (int)bin->size());
    if (!priv->pk) {
        unsigned long e = ERR_get_error();
        char buf[256];
        ERR_error_string_n(e, buf, sizeof(buf));
        xsink->raiseException("SSLPRIVATEKEY-CONSTRUCTOR-ERROR", "%s", buf);
    }
}

QoreSSLPrivateKey::QoreSSLPrivateKey(const QoreString* str, const char* pp, ExceptionSink* xsink) : priv(new qore_sslpk_private(0)) {
    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO mbio(str);

    PEM_read_bio_PrivateKey(mbio.getBIO(), &priv->pk, 0, pp ? (void* )pp : (void* )"_none_");
    if (!priv->pk) {
        xsink->raiseException("SSLPRIVATEKEY-CONSTRUCTOR-ERROR", "error parsing PEM string");
        return;
    }
}

EVP_PKEY* QoreSSLPrivateKey::getData() const {
   return priv->pk;
}

QoreStringNode* QoreSSLPrivateKey::getPEM(ExceptionSink* xsink) const {
    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO bio;
    if (!PEM_write_bio_PrivateKey(*bio, priv->pk, 0, 0, 0, 0, 0)) {
        xsink->raiseException("SSLPRIVATEKEY-ERROR", "could not create PEM string from private key data");
        return nullptr;
    }
    return bio.getAsString();
}

BinaryNode* QoreSSLPrivateKey::getDER(ExceptionSink* xsink) const {
    QoreOpenSSLErrorScope err_scope;
    QoreMemBIO bio;
    if (i2d_PrivateKey_bio(*bio, priv->pk) <= 0) {
        xsink->raiseException("SSLPRIVATEKEY-ERROR", "could not create DER binary from private key data");
        return nullptr;
    }
    return bio.getAsBinary();
}

const char* QoreSSLPrivateKey::getType() const {
    switch (EVP_PKEY_base_id(priv->pk)) {
        case EVP_PKEY_EC:
            return "EC";
        case EVP_PKEY_ED25519:
            return "Ed25519";
        case EVP_PKEY_RSA:
            return "RSA";
        case EVP_PKEY_RSA2:
            return "RSA2";
#ifndef OPENSSL_NO_DSA
        case EVP_PKEY_DSA:
            return "DSA";
        case EVP_PKEY_DSA1:
            return "DSA1";
        case EVP_PKEY_DSA2:
            return "DSA2";
        case EVP_PKEY_DSA3:
            return "DSA3";
        case EVP_PKEY_DSA4:
            return "DSA4";
#endif
#ifndef OPENSSL_NO_DH
        case EVP_PKEY_DH:
            return "DH";
#endif
        default:
            return "unknown";
    }
}

int64 QoreSSLPrivateKey::getVersion() const {
    return 1;
}

// returns the length in bits
int64 QoreSSLPrivateKey::getBitLength() const {
    return (int64)EVP_PKEY_bits(priv->pk);
}

QoreHashNode* QoreSSLPrivateKey::getInfo() const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    h->setKeyValue("type", new QoreStringNode(getType()), 0);
    h->setKeyValue("version", getVersion(), 0);
    h->setKeyValue("bitLength", getBitLength(), 0);
    return h.release();
}

QoreSSLPrivateKey* QoreSSLPrivateKey::pkRefSelf() const {
    const_cast<QoreSSLPrivateKey*>(this)->ref();
    return const_cast<QoreSSLPrivateKey*>(this);
}
