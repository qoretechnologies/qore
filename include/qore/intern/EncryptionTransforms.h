/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    EncryptionTransforms.h

    Qore Programming Language

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_ENCRYPTIONTRANSFORMS_H
#define _QORE_ENCRYPTIONTRANSFORMS_H

#include "qore/Transform.h"

#include <openssl/evp.h>

class EncryptionTransforms {
public:
    //! the value of the \a data_len argument of getCryptoTransform() for a stream
    static constexpr int64 STREAM = -1;

    //! Returns a transform that encrypts or decrypts data
    /** An authenticated (AEAD) cipher requires the reference and the length for the tag to encrypt and the tag to
        decrypt; any other cipher takes no tag and no additional authenticated data.

        @param cipher the name of the cipher
        @param do_crypt true to encrypt, false to decrypt
        @param key the key
        @param key_len the length of \a key
        @param iv the initialization vector or nonce
        @param iv_len the length of \a iv
        @param mac the tag to check when decrypting
        @param mac_len the length of \a mac
        @param tag_length the length of the tag to make when encrypting
        @param mac_ref the reference that the tag is written to at the end of the data when encrypting
        @param aad the additional authenticated data
        @param aad_len the length of \a aad
        @param data_len the length of all the data, or STREAM if it is not known; a cipher that processes all data at
        once needs the length, and the data in one call of Transform::apply()
        @param xsink exception sink

        @return the transform or nullptr if an exception was raised
    */
    DLLLOCAL static Transform* getCryptoTransform(const char* cipher, bool do_crypt, const char* key,
            size_t key_len, const char* iv, size_t iv_len, const char* mac, size_t mac_len,
            size_t tag_length, const ReferenceNode* mac_ref, const char* aad, size_t aad_len, int64 data_len,
            ExceptionSink* xsink);
};

struct CryptoEntry {
    // the length of the key; 0 = variable length key
    unsigned key_len;
    // the OpenSSL cipher type
    const EVP_CIPHER* cipher_type;
    // the length of the initialization vector that the cipher requires; -1 = none, or a nonce of different lengths
    int iv_len;
    // the cipher mode (EVP_CIPH_*_MODE)
    int mode;
    // is the algorithm an AEAD cipher?
    bool aead;
    // does the algorithm take all data in one call only?  Data in parts gives another result than all data or an error,
    // or the algorithm needs the records of TLS
    bool one_call;
    // does the algorithm support CTS?
    bool cts;
    // does the algorithm support TLS 1.1 multiblock operations?
    bool tls_multi;
    // does the algorithm support a random key?
    bool randkey;
};

const EVP_CIPHER* q_lookup_cipher(const char* cipher);
DLLLOCAL QoreHashNode* q_get_cipher_hash(const EVP_CIPHER* c);
// refs #4910: cleanup function to free cached cipher/digest references
DLLLOCAL void crypto_cache_cleanup();

// init hash for giest encryption transformation constant
DLLLOCAL QoreHashNode* init_digest_map_hash();
// init hash for cipher encryption transformation constant
DLLLOCAL QoreHashNode* init_cipher_map_hash();

#endif // _QORE_ENCRYPTIONTRANSFORMS_H
