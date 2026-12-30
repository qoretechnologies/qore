/* indent-tabs-mode: nil -*- */
/*
    EncryptionTransforms.cpp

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

#include "qore/Qore.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/EncryptionTransforms.h"
#include "qore/intern/ql_crypto.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/SharedTransform.h"
#include "qore/intern/QoreForkHandlers.h"

#include <bzlib.h>
#include <cerrno>
#include <climits>
#include <cstring>
#include <map>
#include <string>
#include <zlib.h>

#include <openssl/evp.h>
#include <openssl/des.h>
#include <openssl/hmac.h>

typedef std::map<std::string, std::string> strmap_t;

// thread-safe cache for fetched ciphers to avoid memory leaks
// refs #4910: EVP_CIPHER_fetch() returns references that must be freed
typedef std::map<std::string, EVP_CIPHER*, ltstrcase> cipher_cache_t;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<cipher_cache_t> cipher_cache_storage;
static cipher_cache_t& cipher_cache = cipher_cache_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreThreadLock> cipher_cache_lock_storage;
static QoreThreadLock& cipher_cache_lock = cipher_cache_lock_storage.value;
// the cipher cache can be used in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkThreadLock> cipher_cache_fork_handler(cipher_cache_lock, QFLR_LEAF, "cipher_cache");

// map old cipher names -> new cipher names for backwards compatibility
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<strmap_t> cipher_compat_aliases_storage(strmap_t{
    {"blowfish-cfb", "bf-cfb"},
    {"blowfish-ofb", "bf-ofb"},
    {"desede", "des-ede-cbc"},
    {"desede-cfb", "des-ede-cfb"},
    {"desede-ofb", "des-ede-ofb"},
    {"desede3", "des3"},
    {"desede3-cfb", "des-ede3-cfb"},
    {"desede3-ofb", "des-ede3-ofb"},
    {"cast5", "cast5-cbc"},
    {"aes128", "id-aes128-gcm"},
    {"aes192", "id-aes192-gcm"},
    {"aes256", "id-aes256-gcm"},
});
static strmap_t& cipher_compat_aliases = cipher_compat_aliases_storage.value;

//! The lengths of the nonce and the tag of an authenticated (AEAD) cipher
struct AeadLimits {
    //! the lengths of the nonce in bytes; 0 = the cipher has no nonce
    size_t iv_min, iv_max;
    //! the lengths of the tag in bytes: a bit for each length
    unsigned tags;
    //! the description of the lengths of the tag
    const char* tag_desc;

    DLLLOCAL bool hasTag(size_t len) const {
        return len <= 16 && (tags & (1 << len));
    }
};

//! Returns the lengths for an authenticated (AEAD) cipher, or nullptr if the cipher is not supported
static const AeadLimits* get_aead_limits(const EVP_CIPHER* c, int mode) {
    static constexpr unsigned T16 = 1 << 16;
    // NIST SP 800-38D; the maximum length of the nonce is that of OpenSSL
    static constexpr AeadLimits gcm = {1, 128, 1 << 4 | 1 << 8 | 1 << 12 | 1 << 13 | 1 << 14 | 1 << 15 | T16,
        "4, 8, or 12 - 16"};
    // NIST SP 800-38C
    static constexpr AeadLimits ccm = {7, 13, 1 << 4 | 1 << 6 | 1 << 8 | 1 << 10 | 1 << 12 | 1 << 14 | T16,
        "4, 6, 8, 10, 12, 14, or 16"};
    // RFC 7253
    static constexpr AeadLimits ocb = {1, 15, 1 << 8 | 1 << 12 | T16, "8, 12, or 16"};
    // RFC 5297
    static constexpr AeadLimits siv = {0, 0, T16, "16"};
    // RFC 8452 (GCM-SIV) and RFC 8439 (ChaCha20-Poly1305)
    static constexpr AeadLimits nonce12 = {12, 12, T16, "16"};

    switch (mode) {
        case EVP_CIPH_GCM_MODE: return &gcm;
        case EVP_CIPH_CCM_MODE: return &ccm;
        case EVP_CIPH_OCB_MODE: return &ocb;
        case EVP_CIPH_SIV_MODE: return &siv;
#ifdef EVP_CIPH_GCM_SIV_MODE
        case EVP_CIPH_GCM_SIV_MODE: return &nonce12;
#endif
        default: break;
    }
    return EVP_CIPHER_is_a(c, "ChaCha20-Poly1305") ? &nonce12 : nullptr;
}

//! The flag of ciphers that are combined with an HMAC in encrypt-then-MAC order
/** OpenSSL 3.6 added these ciphers and the flag; with older headers, its value is given here, so that a Qore library
    built with them recognizes such ciphers when it runs with a newer OpenSSL
*/
#ifdef EVP_CIPH_FLAG_ENC_THEN_MAC
static constexpr unsigned long CIPHER_FLAG_ENC_THEN_MAC = EVP_CIPH_FLAG_ENC_THEN_MAC;
#else
static constexpr unsigned long CIPHER_FLAG_ENC_THEN_MAC = 0x10000000;
#endif

//! Returns the length of the initialization vector that a cipher requires in bytes, or -1
/** Each cipher without authentication requires as many bytes as the library gives for it, also a cipher with
    EVP_CIPH_CUSTOM_IV, which handles the vector itself (XTS and key wrapping).  -1 means that the cipher has no vector,
    or that it is an authenticated (AEAD) cipher with nonces of different lengths (see get_aead_limits()).
*/
static int get_required_iv_len(const EVP_CIPHER* c) {
    unsigned long flags = EVP_CIPHER_get_flags(c);
    if ((flags & EVP_CIPH_CUSTOM_IV) && (flags & EVP_CIPH_FLAG_AEAD_CIPHER)) {
        return -1;
    }
    int len = EVP_CIPHER_get_iv_length(c);
    return len > 0 ? len : -1;
}

//! Returns true if a cipher takes all data in one call of EVP_CipherUpdate() only
/** In OpenSSL each call with most of these ciphers processes a message of its own, so that data in parts gives another
    result than all data (XTS and key wrapping) or an error.  The ciphers combined with an HMAC need the records of TLS;
    some take data in parts, but they are not made for streams.  Only the mode and the flags of the cipher decide it.
*/
static bool needs_all_data(const EVP_CIPHER* c) {
    switch (EVP_CIPHER_get_mode(c)) {
        case EVP_CIPH_CCM_MODE:
        case EVP_CIPH_SIV_MODE:
#ifdef EVP_CIPH_GCM_SIV_MODE
        case EVP_CIPH_GCM_SIV_MODE:
#endif
        case EVP_CIPH_XTS_MODE:
        case EVP_CIPH_WRAP_MODE:
            return true;
        case EVP_CIPH_GCM_MODE:
        case EVP_CIPH_OCB_MODE:
            return false;
        default:
            break;
    }
    unsigned long flags = EVP_CIPHER_get_flags(c);
    // CTS (ciphertext stealing), and AEAD ciphers in another mode than those above: ChaCha20-Poly1305, which takes data
    // in parts, and the ciphers combined with an HMAC, which need the records of TLS
    return (flags & EVP_CIPH_FLAG_CTS)
        || ((flags & EVP_CIPH_FLAG_AEAD_CIPHER) && !EVP_CIPHER_is_a(c, "ChaCha20-Poly1305"));
}

class CryptoTransform : public SharedTransform {
public:
    DLLLOCAL CryptoTransform(const char* cipher, bool do_crypt, const char* key, size_t key_len, const char* iv,
            size_t iv_len, const char* mac, size_t mac_len, size_t tag_length, const ReferenceNode* mac_ref,
            const char* aad, size_t aad_len, int64 data_len, ExceptionSink* xsink) : cipher(cipher),
            err(do_crypt ? "ENCRYPT-ERROR" : "DECRYPT-ERROR"), tag_length(tag_length),
            mac_ref(mac_ref ? mac_ref->refRefSelf() : nullptr), do_crypt(do_crypt) {
        // if encrypting, we can't send a mac
        assert(!(do_crypt && (mac || mac_len)));
        // if decrypting, then we can't send a tag length or reference
        assert(!(!do_crypt && (tag_length || mac_ref)));

        if (findCipher(cipher, do_crypt, xsink)
            || checkArguments(iv, iv_len, mac_len, aad_len, data_len, xsink)) {
            assert(*xsink);
            return;
        }

        // a shorter vector is refused; the pointer of an empty value can be nullptr
        if (ce.iv_len > 0 && iv_len < static_cast<size_t>(ce.iv_len)) {
            xsink->raiseException(err, "cannot create a %scryption transformation object for algorithm '%s' with an "
                "initialization vector of size %zu; %d bytes are required", do_crypt ? "en" : "de", cipher, iv_len,
                ce.iv_len);
            return;
        }

        if (key_len < ce.key_len) {
            xsink->raiseException(err, "%scryption algorithm '%s' requires a key length of %u bytes; got %zu byte%s",
                do_crypt ? "en" : "de", cipher, ce.key_len, key_len, key_len == 1 ? "" : "s");
            return;
        }

        state = STATE_OK;
        QoreOpenSSLErrorScope err_scope;

        EVP_CipherInit_ex(*ctx, ce.cipher_type, nullptr, nullptr, nullptr, do_crypt);

        if (ce.aead && !limits->iv_max) {
            // the cipher has no nonce
            iv = nullptr;
        }
        if (iv && ce.aead) {
            //printd(5, "CryptoTransform::CryptoTransform() %s: setting iv_len: %zu\n", cipher, iv_len);
            // see checkArguments()
            assert(iv_len);
            if (!EVP_CIPHER_CTX_ctrl(*ctx, EVP_CTRL_AEAD_SET_IVLEN, static_cast<int>(iv_len), nullptr)) {
                xsink->raiseException(err, "error setting %s initialization vector length: %zu", cipher, iv_len);
                state = STATE_ERROR;
                return;
            }
        }

        // CCM and OCB calculate with the length of the tag, which must be set before the key; CCM takes the tag itself
        // before the key when decrypting
        if (ce.mode == EVP_CIPH_CCM_MODE || ce.mode == EVP_CIPH_OCB_MODE) {
            bool set_mac = !do_crypt && ce.mode == EVP_CIPH_CCM_MODE;
            if (setTag(do_crypt ? tag_length : mac_len, set_mac ? mac : nullptr, xsink)) {
                return;
            }
        }

        if (key_len) {
            if (key_len > EVP_MAX_KEY_LENGTH) {
                key_len = EVP_MAX_KEY_LENGTH;
            }

            //printd(5, "CryptoTransform::CryptoTransform() %scrypt %s: ce.key_len: %u key_len: %zu\n",
            //    do_crypt ? "en" : "de", cipher, ce.key_len, key_len);
            if (!EVP_CIPHER_CTX_set_key_length(*ctx, static_cast<int>(key_len))
                || !EVP_CipherInit_ex(*ctx, nullptr, nullptr, (const unsigned char*)key, (const unsigned char*)iv, -1)) {
                bool ok = false;
                if (ce.key_len && ce.key_len != key_len) {
                    key_len = ce.key_len;
                    if (EVP_CIPHER_CTX_set_key_length(*ctx, static_cast<int>(key_len))
                        && EVP_CipherInit_ex(*ctx, nullptr, nullptr, (const unsigned char*)key,
                            (const unsigned char*)iv, -1)) {
                        ok = true;
                    }
                }
                if (!ok) {
                    // should not happen
                    xsink->raiseException(err, "error setting %s key length: %zu", cipher, key_len);
                    state = STATE_ERROR;
                    return;
                }
            }
        }

        if (ce.aead) {
            if (!do_crypt && ce.mode != EVP_CIPH_CCM_MODE && setTag(mac_len, mac, xsink)) {
                return;
            }

            int outlen;
            // CCM needs the length of the data before the AAD and the data
            if (ce.mode == EVP_CIPH_CCM_MODE
                && !EVP_CipherUpdate(*ctx, nullptr, &outlen, nullptr, static_cast<int>(data_len))) {
                xsink->raiseException(err, "error setting %s data length: " QLLD, cipher, data_len);
                state = STATE_ERROR;
                return;
            }

            if (aad_len
                && !EVP_CipherUpdate(*ctx, nullptr, &outlen, (const unsigned char*)aad, static_cast<int>(aad_len))) {
                xsink->raiseException(err, "error setting %s AAD length: %zu", cipher, aad_len);
                state = STATE_ERROR;
                return;
            }
        }
    }

    DLLLOCAL ~CryptoTransform() {
        if (mac_ref) {
            ExceptionSink xsink;
            mac_ref->deref(&xsink);
            xsink.clear();
        }
    }

    DLLLOCAL std::pair<int64, int64> apply(const void* src, int64 srcLen, void* dst, int64 dstLen,
            ExceptionSink* xsink) {
        if (state == STATE_DONE) {
            if (src && srcLen) {
                state = STATE_ERROR;
                xsink->raiseException(err, "cannot process data after the end of the %s data", cipher.c_str());
            }
            return std::make_pair(0, 0);
        }

        if (state != STATE_OK) {
            xsink->raiseException(err, "invalid encryption stream state");
            return std::make_pair(0, 0);
        }

        // the output of the end of the input and of the smallest part of the input can be a block long
        if (dstLen <= EVP_MAX_BLOCK_LENGTH) {
            assert(false);
            xsink->raiseException(err, "an output buffer of more than %d bytes is required; got " QLLD,
                EVP_MAX_BLOCK_LENGTH, dstLen);
            return std::make_pair(0, 0);
        }

        QoreOpenSSLErrorScope err_scope;
        if (!src) {
            // if the input is done
            int tmplen;
            // a cipher that authenticates all data in one call needs the call also if there is no data
            if (ce.aead && ce.one_call && !updated
                && !EVP_CipherUpdate(*ctx, (unsigned char*)dst, &tmplen, (const unsigned char*)"", 0)) {
                raiseDataError(xsink);
                return std::make_pair(0, 0);
            }
            if (!EVP_CipherFinal_ex(*ctx, (unsigned char*)dst, &tmplen)) {
                if (ce.aead) {
                    raiseDataError(xsink);
                    return std::make_pair(0, 0);
                }
                xsink->raiseException(err, "error %scrypting final %s block", do_crypt ? "en" : "de", cipher.c_str());
                state = STATE_ERROR;
                return std::make_pair(0, 0);
            }
            //printd(5, "src: %p srlen: %d dst: %p dstLen: %d tmplen: %d\n", src, srcLen, dst, dstLen, tmplen);

            // get the tag and write it to the MAC reference
            if (ce.aead && do_crypt) {
                SimpleRefHolder<BinaryNode> mac(new BinaryNode);
                if (mac->preallocate(tag_length, xsink)) {
                    state = STATE_ERROR;
                    return std::make_pair(0, 0);
                }
                if (!EVP_CIPHER_CTX_ctrl(*ctx, EVP_CTRL_AEAD_GET_TAG, static_cast<int>(tag_length),
                    const_cast<void*>(mac->getPtr()))) {
                    xsink->raiseException(err, "error getting %s tag (MAC) length: %zu", cipher.c_str(), tag_length);
                    state = STATE_ERROR;
                    return std::make_pair(0, 0);
                }

                // write to reference
                QoreTypeSafeReferenceHelper rh(mac_ref, xsink);
                if (rh) {
                    rh.assign(mac.release());
                }
                if (*xsink) {
                    state = STATE_ERROR;
                    return std::make_pair(0, 0);
                }
            }

            state = STATE_DONE;
            return std::make_pair(0, tmplen);
        }
        // empty input produces no output: all output that the input taken before could give has been returned
        if (!srcLen) {
            return std::make_pair(0, 0);
        }
        assert(srcLen > 0);

        // issue #3111: the output for a part of the input can be up to a block longer than the part, so only as much
        // input is taken as the output buffer has room for; the caller gives the rest in the next call.  The lengths
        // of the part and of its output are both int in EVP_CipherUpdate()
        int64 len = QORE_MIN(srcLen, dstLen - EVP_MAX_BLOCK_LENGTH);
        if (len > INT_MAX - EVP_MAX_BLOCK_LENGTH) {
            len = INT_MAX - EVP_MAX_BLOCK_LENGTH;
        }

        // a cipher that processes all data at once cannot take it in parts
        if (ce.one_call && (updated || len < srcLen)) {
            xsink->raiseException(err, "the algorithm '%s' needs all data in one call", cipher.c_str());
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        updated = true;

        // issue #3111 outlen is output-only in EVP_CipherUpdate()
        int outlen;
        if (!EVP_CipherUpdate(*ctx, (unsigned char*)dst, &outlen, (const unsigned char*)src, static_cast<int>(len))) {
            if (ce.aead) {
                raiseDataError(xsink);
                return std::make_pair(0, 0);
            }
            xsink->raiseException(err, "error %scrypting %s block", do_crypt ? "en" : "de", cipher.c_str());
            state = STATE_ERROR;
            return std::make_pair(0, 0);
        }
        //printd(5, "CryptoTransform::apply() %s: OK\n", cipher);

        // issue #3111: make sure we did not overwrite our meemory buffer
        assert(outlen <= dstLen);

        //printd(5, "CryptoTransform::apply() %scrypt %s: src: %p srcLen: %lld len: %lld dst: %p dstLen: %lld "
        //    "outlen: %d *xsink: %d\n", do_crypt ? "en" : "de", cipher, src, srcLen, len, dst, dstLen, outlen,
        //    (bool)*xsink);
        return std::make_pair(len, outlen);
    }

    DLLLOCAL virtual size_t outputBufferSize() {
        return BUFSIZE + (EVP_MAX_BLOCK_LENGTH * 2);
    }

    DLLLOCAL virtual size_t inputBufferSize() {
        return BUFSIZE;
    }

private:
    DLLLOCAL static constexpr size_t BUFSIZE = 4096;

    // the name is kept, as a stream uses the transform after the call that made it
    std::string cipher;
    CryptoEntry ce;
    QoreEvpCipherCtxHelper ctx;
    const char* err;
    enum State {
        STATE_OK, STATE_DONE, STATE_ERROR, STATE_NOT_INIT
    };

    State state = STATE_NOT_INIT;

    // the lengths of the nonce and the tag of an AEAD cipher
    const AeadLimits* limits = nullptr;

    // true once data has been processed
    bool updated = false;

    // number of bytes in MAC requested
    size_t tag_length;
    // reference to store the MAC
    ReferenceNode* mac_ref;

    bool do_crypt;

    DLLLOCAL int findCipher(const char* cipher, bool do_crypt, ExceptionSink* xsink) {
        ce.cipher_type = q_lookup_cipher(cipher);
        if (!ce.cipher_type) {
            xsink->raiseException(err, "unknown %scryption algorithm '%s'", do_crypt ? "en" : "de", cipher);
            return -1;
        }

        ce.mode = EVP_CIPHER_get_mode(ce.cipher_type);
        ce.one_call = needs_all_data(ce.cipher_type);
        unsigned long flags = EVP_CIPHER_get_flags(ce.cipher_type);
        ce.iv_len = get_required_iv_len(ce.cipher_type);
        ce.aead = flags & EVP_CIPH_FLAG_AEAD_CIPHER ? true : false;
        ce.cts = flags & EVP_CIPH_FLAG_CTS ? true : false;
        ce.tls_multi = flags & EVP_CIPH_FLAG_TLS1_1_MULTIBLOCK ? true : false;
        ce.randkey = flags & EVP_CIPH_RAND_KEY ? true : false;

        ce.key_len = EVP_CIPHER_get_key_length(ce.cipher_type);

        return 0;
    }

    //! Checks the arguments that depend on the cipher; returns -1 if an exception was raised
    DLLLOCAL int checkArguments(const char* iv, size_t iv_len, size_t mac_len, size_t aad_len, int64 data_len,
            ExceptionSink* xsink) {
        if (ce.aead) {
            limits = get_aead_limits(ce.cipher_type, ce.mode);
        }
        // the other ciphers with the AEAD flag are combined with an HMAC and process TLS records only, as those with
        // the encrypt-then-MAC flag, which have no AEAD flag (OpenSSL 3.6 on AArch64)
        if ((ce.aead && !limits) || (EVP_CIPHER_get_flags(ce.cipher_type) & CIPHER_FLAG_ENC_THEN_MAC)) {
            xsink->raiseException(err, "the algorithm '%s' is for TLS records only", cipher.c_str());
            return -1;
        }

        if (ce.one_call) {
            if (data_len == EncryptionTransforms::STREAM) {
                xsink->raiseException(err, "the algorithm '%s' needs all data at once and cannot be used in a stream; "
                    "use %s", cipher.c_str(), do_crypt ? "encrypt()" : "decrypt_to_binary() or decrypt_to_string()");
                return -1;
            }
            if (data_len > INT_MAX - EVP_MAX_BLOCK_LENGTH) {
                xsink->raiseException(err, "the algorithm '%s' needs all data at once and takes at most %d bytes; got "
                    QLLD, cipher.c_str(), INT_MAX - EVP_MAX_BLOCK_LENGTH, data_len);
                return -1;
            }
        }

        if (!ce.aead) {
            if (mac_ref || tag_length || mac_len) {
                xsink->raiseException(err, "the algorithm '%s' has no authentication and cannot %s a tag (MAC)",
                    cipher.c_str(), do_crypt ? "make" : "check");
                return -1;
            }
            if (aad_len) {
                xsink->raiseException(err, "the algorithm '%s' has no authentication and cannot use additional "
                    "authenticated data", cipher.c_str());
                return -1;
            }
            return 0;
        }

        // the data can be decrypted only with its tag
        size_t len = do_crypt ? tag_length : mac_len;
        if (!len || (do_crypt && !mac_ref)) {
            xsink->raiseException(err, do_crypt
                ? "the algorithm '%s' makes a tag (MAC) that is required to decrypt the data; the mac and mac_size "
                    "arguments are required"
                : "the tag (MAC) is missing: the algorithm '%s' requires the tag made when the data was encrypted",
                cipher.c_str());
            return -1;
        }
        if (!limits->hasTag(len)) {
            xsink->raiseException(err, "the algorithm '%s' has a tag (MAC) of %s bytes; got %zu", cipher.c_str(),
                limits->tag_desc, len);
            return -1;
        }

        if (!limits->iv_max) {
            // the default value of the argument is not a nonce
            for (size_t i = 0; i < iv_len; ++i) {
                if (iv[i]) {
                    xsink->raiseException(err, "the algorithm '%s' has no initialization vector or nonce; a nonce can "
                        "be given in the additional authenticated data", cipher.c_str());
                    return -1;
                }
            }
        } else if (iv_len < limits->iv_min || iv_len > limits->iv_max) {
            if (limits->iv_min == limits->iv_max) {
                xsink->raiseException(err, "the algorithm '%s' requires a nonce of %zu bytes; got %zu", cipher.c_str(),
                    limits->iv_min, iv_len);
            } else {
                xsink->raiseException(err, "the algorithm '%s' requires a nonce of %zu - %zu bytes; got %zu",
                    cipher.c_str(), limits->iv_min, limits->iv_max, iv_len);
            }
            return -1;
        }

        if (aad_len > INT_MAX) {
            xsink->raiseException(err, "at most %d bytes of additional authenticated data are supported; got %zu",
                INT_MAX, aad_len);
            return -1;
        }
        return 0;
    }

    //! Sets the length of the tag, or the tag to check; returns -1 if an exception was raised
    DLLLOCAL int setTag(size_t len, const char* tag, ExceptionSink* xsink) {
        if (EVP_CIPHER_CTX_ctrl(*ctx, EVP_CTRL_AEAD_SET_TAG, static_cast<int>(len), const_cast<char*>(tag)) <= 0) {
            xsink->raiseException(err, "error setting %s tag (MAC) length: %zu", cipher.c_str(), len);
            state = STATE_ERROR;
            return -1;
        }
        return 0;
    }

    //! Raises the exception for an error of an AEAD cipher with the data
    DLLLOCAL void raiseDataError(ExceptionSink* xsink) {
        state = STATE_ERROR;
        if (do_crypt) {
            xsink->raiseException(err, "error encrypting final %s block", cipher.c_str());
        } else {
            xsink->raiseException(err, "error decrypting final %s block: the data, the tag (MAC), the additional "
                "authenticated data, the key or the nonce is not the one of the encryption", cipher.c_str());
        }
    }
};

Transform* EncryptionTransforms::getCryptoTransform(const char* cipher, bool do_crypt, const char* key,
    size_t key_len, const char* iv, size_t iv_len, const char* mac, size_t mac_len, size_t tag_length,
    const ReferenceNode* mac_ref, const char* aad, size_t aad_len, int64 data_len, ExceptionSink* xsink) {
    ReferenceHolder<Transform> rv(new CryptoTransform(cipher, do_crypt, key, key_len, iv, iv_len, mac, mac_len,
        tag_length, mac_ref, aad, aad_len, data_len, xsink), xsink);
    return *xsink ? nullptr : rv.release();
}

#include <openssl/provider.h>
#include <openssl/kdf.h>
#include <openssl/encoder.h>
#include <openssl/decoder.h>
#include <openssl/safestack.h>

/* Checks to see if algorithms are fetchable */
#define IS_FETCHABLE(type, TYPE)                                \
    static int is_ ## type ## _fetchable(const TYPE *alg)       \
    {                                                           \
        TYPE *impl;                                             \
        const char *name = TYPE ## _get0_name(alg);             \
                                                                \
        ERR_set_mark();                                         \
        impl = TYPE ## _fetch(nullptr, name, nullptr);          \
        ERR_pop_to_mark();                                      \
        if (impl == NULL)                                       \
            return 0;                                           \
        TYPE ## _free(impl);                                    \
        return 1;                                               \
    }
IS_FETCHABLE(cipher, EVP_CIPHER)
IS_FETCHABLE(digest, EVP_MD)
/* currently unused
IS_FETCHABLE(mac, EVP_MAC)
IS_FETCHABLE(kdf, EVP_KDF)
IS_FETCHABLE(rand, EVP_RAND)
IS_FETCHABLE(keymgmt, EVP_KEYMGMT)
IS_FETCHABLE(signature, EVP_SIGNATURE)
IS_FETCHABLE(kem, EVP_KEM)
IS_FETCHABLE(asym_cipher, EVP_ASYM_CIPHER)
IS_FETCHABLE(keyexch, EVP_KEYEXCH)
IS_FETCHABLE(decoder, OSSL_DECODER)
IS_FETCHABLE(encoder, OSSL_ENCODER)
*/

DEFINE_STACK_OF(EVP_CIPHER)
DEFINE_STACK_OF(EVP_MD)

static int cipher_cmp(const EVP_CIPHER* const* a, const EVP_CIPHER* const* b) {
    return strcmp(OSSL_PROVIDER_get0_name(EVP_CIPHER_get0_provider(*a)),
        OSSL_PROVIDER_get0_name(EVP_CIPHER_get0_provider(*b)));
}

static void collect_ciphers(EVP_CIPHER* cipher, void* stack) {
    STACK_OF(EVP_CIPHER)* cipher_stack = (STACK_OF(EVP_CIPHER)*)stack;

    if (is_cipher_fetchable(cipher) && sk_EVP_CIPHER_push(cipher_stack, cipher) > 0) {
        EVP_CIPHER_up_ref(cipher);
    }
}

static int md_cmp(const EVP_MD* const* a, const EVP_MD* const* b) {
    return strcmp(OSSL_PROVIDER_get0_name(EVP_MD_get0_provider(*a)),
                  OSSL_PROVIDER_get0_name(EVP_MD_get0_provider(*b)));
}

static void collect_digests(EVP_MD* digest, void* stack) {
    STACK_OF(EVP_MD)* digest_stack = (STACK_OF(EVP_MD)*)stack;
    if (is_digest_fetchable(digest) && q_digest_has_length(digest) && !q_digest_needs_key(digest)
        && sk_EVP_MD_push(digest_stack, digest) > 0) {
        EVP_MD_up_ref(digest);
    }
}

static int name_cmp(const char* const* a, const char* const* b) {
    return qore_ascii_strcasecmp(*a, *b);
}

static void collect_names(const char* name, void* stack) {
    STACK_OF(OPENSSL_CSTRING)* names = (STACK_OF(OPENSSL_CSTRING)*)stack;
    sk_OPENSSL_CSTRING_push(names, name);
}

const EVP_CIPHER* q_lookup_cipher(const char* cipher) {
    // first lookup aliases for backwards compatibility
    strmap_t::const_iterator i = cipher_compat_aliases.find(cipher);
    if (i != cipher_compat_aliases.end()) {
        cipher = i->second.c_str();
    }

    // refs #4910: use cache to avoid memory leaks from EVP_CIPHER_fetch()
    AutoLocker al(cipher_cache_lock);
    cipher_cache_t::iterator ci = cipher_cache.find(cipher);
    if (ci != cipher_cache.end()) {
        return ci->second;
    }

    // fetch and cache
    QoreOpenSSLErrorScope err_scope;
    EVP_CIPHER* c = EVP_CIPHER_fetch(nullptr, cipher, nullptr);
    if (c) {
        cipher_cache[cipher] = c;
    }
    return c;
}

QoreHashNode* q_get_cipher_hash(const EVP_CIPHER* c) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    qore_hash_private* priv = qore_hash_private::get(**rv);

    const char* str = EVP_CIPHER_get0_name(c);
    if (str) {
        priv->setKeyValueIntern("name", new QoreStringNode(str));
    }
    str = EVP_CIPHER_get0_description(c);
    if (str) {
        priv->setKeyValueIntern("desc", new QoreStringNode(str));
    }
    {
        const char* type;
        switch (EVP_CIPHER_get_mode(c)) {
            case EVP_CIPH_ECB_MODE: type = "ECB"; break;
            case EVP_CIPH_CBC_MODE: type = "CBC"; break;
            case EVP_CIPH_CFB_MODE: type = "CFB"; break;
            case EVP_CIPH_OFB_MODE: type = "OFB"; break;
            case EVP_CIPH_CTR_MODE: type = "CTR"; break;
            case EVP_CIPH_GCM_MODE: type = "GCM"; break;
            case EVP_CIPH_CCM_MODE: type = "CCM"; break;
            case EVP_CIPH_XTS_MODE: type = "XTS"; break;
            case EVP_CIPH_WRAP_MODE: type = "WRAP"; break;
            case EVP_CIPH_OCB_MODE: type = "OCB"; break;
            case EVP_CIPH_SIV_MODE: type = "SIV"; break;
            case EVP_CIPH_STREAM_CIPHER: type = "STREAM"; break;
            default: type = "unknown"; break;
        }
        priv->setKeyValueIntern("type", new QoreStringNode(type));
    }

    priv->setKeyValueIntern("key_len", EVP_CIPHER_get_key_length(c));

    //const OSSL_PROVIDER* provider = EVP_CIPHER_get0_provider(c);
    unsigned long flags = EVP_CIPHER_get_flags(c);
    priv->setKeyValueIntern("iv_len", get_required_iv_len(c));
    priv->setKeyValueIntern("aead", flags & EVP_CIPH_FLAG_AEAD_CIPHER ? true : false);
    priv->setKeyValueIntern("cts", flags & EVP_CIPH_FLAG_CTS ? true : false);
    priv->setKeyValueIntern("tls_multi", flags & EVP_CIPH_FLAG_TLS1_1_MULTIBLOCK ? true : false);
    priv->setKeyValueIntern("randkey", flags & EVP_CIPH_RAND_KEY ? true : false);

    return rv.release();
}

// returns true for the values of the constants CRYPTO_DIGEST_MD5, CRYPTO_DIGEST_SHA1 and CRYPTO_DIGEST_RIPEMD160: their
// digests have OpenSSL names that sort after them ("SSL3-MD5", "SSL3-SHA1" and "RMD160")
static bool is_digest_constant(const QoreString& name) {
    return name == "md5" || name == "sha1" || name == "ripemd160";
}

QoreHashNode* init_digest_map_hash() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);
    qore_hash_private* priv = qore_hash_private::get(**rv);

    // get all digests
    STACK_OF(EVP_MD)* digests = sk_EVP_MD_new(md_cmp);
    if (digests) {
        EVP_MD_do_all_provided(nullptr, collect_digests, digests);
        sk_EVP_MD_sort(digests);

        for (int i = 0; i < sk_EVP_MD_num(digests); ++i) {
            const EVP_MD* m = sk_EVP_MD_value(digests, i);
            STACK_OF(OPENSSL_CSTRING)* names = sk_OPENSSL_CSTRING_new(name_cmp);
            if (names && EVP_MD_names_do_all(m, collect_names, names)) {
                sk_OPENSSL_CSTRING_sort(names);
                // add the last name in the list, and the name of a constant
                int len = sk_OPENSSL_CSTRING_num(names);
                for (int j = 0; j < len; ++j) {
                    QoreString str(sk_OPENSSL_CSTRING_value(names, j));
                    str.tolwr();
                    if (j == len - 1 || is_digest_constant(str)) {
                        priv->setKeyValueIntern(str.c_str(), true);
                    }
                }
            }
            sk_OPENSSL_CSTRING_free(names);
        }
        sk_EVP_MD_pop_free(digests, EVP_MD_free);
    }

    return rv.release();
}

// returns hash<string, hash<auto>>; each entry describes the cipher that q_lookup_cipher() returns for its key
QoreHashNode* init_cipher_map_hash() {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoHashTypeInfo), nullptr);
    qore_hash_private* priv = qore_hash_private::get(**rv);

    STACK_OF(EVP_CIPHER)* ciphers = sk_EVP_CIPHER_new(cipher_cmp);
    if (ciphers) {
        EVP_CIPHER_do_all_provided(nullptr, collect_ciphers, ciphers);
        sk_EVP_CIPHER_sort(ciphers);

        for (int i = 0; i < sk_EVP_CIPHER_num(ciphers); ++i) {
            const EVP_CIPHER* c = sk_EVP_CIPHER_value(ciphers, i);
            STACK_OF(OPENSSL_CSTRING)* names = sk_OPENSSL_CSTRING_new(name_cmp);
            if (names && EVP_CIPHER_names_do_all(c, collect_names, names)) {
                sk_OPENSSL_CSTRING_sort(names);
                // add only the last name in the list that is not a short name of Qore in lower case, as such a name
                // can be that of another cipher: "AES256" is AES-256-CBC, and "aes256" is AES-256-GCM
                for (int j = sk_OPENSSL_CSTRING_num(names) - 1; j >= 0; --j) {
                    QoreString str(sk_OPENSSL_CSTRING_value(names, j));
                    str.tolwr();
                    if (cipher_compat_aliases.find(str.c_str()) == cipher_compat_aliases.end()) {
                        //printd(5, "init_cipher_map_hash() adding cipher %d (%d): '%s'\n", i, j, str.c_str());
                        priv->setKeyValueIntern(str.c_str(), q_get_cipher_hash(c));
                        break;
                    }
                }
            }
            sk_OPENSSL_CSTRING_free(names);
        }
        sk_EVP_CIPHER_pop_free(ciphers, EVP_CIPHER_free);
    }

    // add the short names whose cipher the OpenSSL library provides
    for (auto& i : cipher_compat_aliases) {
        const EVP_CIPHER* c = q_lookup_cipher(i.first.c_str());
        if (c) {
            priv->setKeyValueIntern(i.first.c_str(), q_get_cipher_hash(c));
        }
    }

    return rv.release();
}

void crypto_cache_cleanup() {
    // refs #4910: free all cached cipher references
    {
        AutoLocker al(cipher_cache_lock);
        for (auto& i : cipher_cache) {
            EVP_CIPHER_free(i.second);
        }
        cipher_cache.clear();
    }
    // also clean up digest cache
    digest_cache_cleanup();
}
