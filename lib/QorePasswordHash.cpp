/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePasswordHash.cpp

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

// Password hashing: password_hash(), password_verify(), password_needs_rehash(), password_get_info(),
// get_password_hash_algorithms(), and the raw scrypt() and argon2id() KDFs (see design/password-hashing.md).
// The KDFs are OpenSSL's EVP_KDF implementations (ARGON2ID, SCRYPT, PBKDF2) and the vendored Openwall crypt_blowfish
// (lib/QoreBcrypt.cpp); this file only validates parameters and encodes and parses the hash strings.

#include <qore/Qore.h>
#include "qore/intern/QorePasswordHash.h"
#include "qore/intern/QoreBcrypt.h"
#include "qore/intern/QoreSandboxMemory.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <new>

QoreSecureBuffer::QoreSecureBuffer(size_t size) : len(size) {
    // at least one byte, so that data() is never a null pointer (OpenSSL rejects a null octet string)
    buf = new unsigned char[size ? size : 1]();
}

QoreSecureBuffer& QoreSecureBuffer::operator=(QoreSecureBuffer&& old) noexcept {
    if (this != &old) {
        clear();
        buf = old.buf;
        len = old.len;
        old.buf = nullptr;
        old.len = 0;
    }
    return *this;
}

void QoreSecureBuffer::clear() noexcept {
    if (buf) {
        OPENSSL_cleanse(buf, len ? len : 1);
        delete[] buf;
        buf = nullptr;
    }
    len = 0;
}

namespace {
//! the password hash algorithms, in the order of PasswordHashAlgorithm and get_password_hash_algorithms()
enum class PhAlg : int {
    Argon2id = 0,
    Scrypt = 1,
    Bcrypt = 2,
    Pbkdf2Sha256 = 3,
    Pbkdf2Sha512 = 4,
};

constexpr int PH_ALG_COUNT = 5;

constexpr const char* ph_alg_names[PH_ALG_COUNT] = {
    "argon2id", "scrypt", "bcrypt", "pbkdf2-sha256", "pbkdf2-sha512",
};

constexpr const char* PH_ERR = "PASSWORD-HASH-ERROR";
constexpr const char* PH_UNAVAILABLE = "PASSWORD-HASH-UNAVAILABLE";

// the maximum length of a hash string that is parsed at all
constexpr size_t PH_MAX_HASH_STRING_LEN = 512;

// bounds: see the table in design/password-hashing.md and in the password_hashing doxygen group
constexpr int64 PH_ARGON2_MIN_T = 1;
constexpr int64 PH_ARGON2_MAX_T = 64;
constexpr int64 PH_ARGON2_MAX_M = 1048576;         // KiB (1 GiB)
constexpr int64 PH_MIN_P = 1;
constexpr int64 PH_MAX_P = 16;
constexpr int64 PH_SCRYPT_MIN_LN = 1;
constexpr int64 PH_SCRYPT_MAX_LN = 24;
constexpr int64 PH_SCRYPT_MIN_R = 1;
constexpr int64 PH_SCRYPT_MAX_R = 32;
constexpr int64 PH_SCRYPT_MAX_MEMORY = 1073741824; // bytes (1 GiB)
constexpr int64 PH_BCRYPT_MIN_COST = 4;
constexpr int64 PH_BCRYPT_MAX_COST = 20;
constexpr int64 PH_PBKDF2_MIN_ITER_HASH = 1000;
constexpr int64 PH_PBKDF2_MIN_ITER_STORED = 1;
constexpr int64 PH_MIN_SALT_HASH = 16;
constexpr int64 PH_MIN_SALT_STORED = 0;
constexpr int64 PH_ARGON2_MIN_SALT = 8;            // OpenSSL's and the reference implementation's minimum
constexpr int64 PH_MAX_SALT = 64;
constexpr int64 PH_MIN_KEY = 16;
constexpr int64 PH_MAX_KEY = 64;

// raw argon2id()
constexpr int64 PH_RAW_ARGON2_MIN_KEY = 4;
constexpr int64 PH_RAW_ARGON2_MAX_KEY = 1024;
// raw scrypt()
constexpr int64 PH_RAW_SCRYPT_MAX_N = static_cast<int64>(1) << PH_SCRYPT_MAX_LN;
constexpr int64 PH_RAW_SCRYPT_MAX_KEY = 1024;

// the Argon2 version: 1.3 (0x13, "v=19")
constexpr unsigned PH_ARGON2_VERSION = 0x13;

// defaults (OWASP Password Storage Cheat Sheet)
constexpr int64 PH_DEF_ARGON2_T = 2;
constexpr int64 PH_DEF_ARGON2_M = 19456;
constexpr int64 PH_DEF_ARGON2_P = 1;
constexpr int64 PH_DEF_SCRYPT_LN = 15;
constexpr int64 PH_DEF_SCRYPT_R = 8;
constexpr int64 PH_DEF_SCRYPT_P = 3;
constexpr int64 PH_DEF_BCRYPT_COST = 12;
constexpr int64 PH_DEF_PBKDF2_SHA256_ITER = 600000;
constexpr int64 PH_DEF_PBKDF2_SHA512_ITER = 210000;
constexpr int64 PH_DEF_SALT = 16;
constexpr int64 PH_DEF_KEY = 32;

//! the options of PasswordHashOptions
enum PhOpt : unsigned {
    PH_OPT_COST = (1 << 0),
    PH_OPT_ITERATIONS = (1 << 1),
    PH_OPT_LOG_N = (1 << 2),
    PH_OPT_BLOCK_SIZE = (1 << 3),
    PH_OPT_PARALLELISM = (1 << 4),
    PH_OPT_MEMORY_KIB = (1 << 5),
    PH_OPT_SALT_LENGTH = (1 << 6),
    PH_OPT_KEY_LENGTH = (1 << 7),
};

//! the parameters of a password hash
struct PhParams {
    PhAlg alg = PhAlg::Argon2id;
    int64 cost = 0;
    int64 iterations = 0;
    int64 log_n = 0;
    int64 block_size = 0;
    int64 parallelism = 0;
    int64 memory_kib = 0;
    int64 salt_length = 0;
    int64 key_length = 0;
};

struct PhOptDesc {
    const char* key;
    PhOpt opt;
    int64 PhParams::* field;
};

constexpr PhOptDesc ph_opts[] = {
    {"cost", PH_OPT_COST, &PhParams::cost},
    {"iterations", PH_OPT_ITERATIONS, &PhParams::iterations},
    {"log_n", PH_OPT_LOG_N, &PhParams::log_n},
    {"block_size", PH_OPT_BLOCK_SIZE, &PhParams::block_size},
    {"parallelism", PH_OPT_PARALLELISM, &PhParams::parallelism},
    {"memory_kib", PH_OPT_MEMORY_KIB, &PhParams::memory_kib},
    {"salt_length", PH_OPT_SALT_LENGTH, &PhParams::salt_length},
    {"key_length", PH_OPT_KEY_LENGTH, &PhParams::key_length},
};

//! returns the options that apply to the algorithm
unsigned ph_alg_opts(PhAlg alg) {
    switch (alg) {
        case PhAlg::Argon2id:
            return PH_OPT_ITERATIONS | PH_OPT_MEMORY_KIB | PH_OPT_PARALLELISM | PH_OPT_SALT_LENGTH
                | PH_OPT_KEY_LENGTH;
        case PhAlg::Scrypt:
            return PH_OPT_LOG_N | PH_OPT_BLOCK_SIZE | PH_OPT_PARALLELISM | PH_OPT_SALT_LENGTH | PH_OPT_KEY_LENGTH;
        case PhAlg::Bcrypt:
            return PH_OPT_COST;
        case PhAlg::Pbkdf2Sha256:
        case PhAlg::Pbkdf2Sha512:
            return PH_OPT_ITERATIONS | PH_OPT_SALT_LENGTH | PH_OPT_KEY_LENGTH;
    }
    assert(false);
    return 0;
}

const char* ph_alg_name(PhAlg alg) {
    return ph_alg_names[static_cast<int>(alg)];
}

bool ph_is_pbkdf2(PhAlg alg) {
    return alg == PhAlg::Pbkdf2Sha256 || alg == PhAlg::Pbkdf2Sha512;
}

//! returns the default parameters of the algorithm
PhParams ph_defaults(PhAlg alg) {
    PhParams p;
    p.alg = alg;
    switch (alg) {
        case PhAlg::Argon2id:
            p.iterations = PH_DEF_ARGON2_T;
            p.memory_kib = PH_DEF_ARGON2_M;
            p.parallelism = PH_DEF_ARGON2_P;
            p.salt_length = PH_DEF_SALT;
            p.key_length = PH_DEF_KEY;
            break;
        case PhAlg::Scrypt:
            p.log_n = PH_DEF_SCRYPT_LN;
            p.block_size = PH_DEF_SCRYPT_R;
            p.parallelism = PH_DEF_SCRYPT_P;
            p.salt_length = PH_DEF_SALT;
            p.key_length = PH_DEF_KEY;
            break;
        case PhAlg::Bcrypt:
            p.cost = PH_DEF_BCRYPT_COST;
            p.salt_length = QORE_BCRYPT_SALT_LEN;
            break;
        case PhAlg::Pbkdf2Sha256:
            p.iterations = PH_DEF_PBKDF2_SHA256_ITER;
            p.salt_length = PH_DEF_SALT;
            p.key_length = PH_DEF_KEY;
            break;
        case PhAlg::Pbkdf2Sha512:
            p.iterations = PH_DEF_PBKDF2_SHA512_ITER;
            p.salt_length = PH_DEF_SALT;
            // the digest size, as passlib uses
            p.key_length = 64;
            break;
    }
    return p;
}

//! returns the memory that OpenSSL's scrypt needs for the parameters (crypto/evp/pbe_scrypt.c, providers' kdf_scrypt.c)
uint64_t ph_scrypt_memory(uint64_t n, uint64_t r, uint64_t p) {
    // all parameters are bounded by the caller: n <= 2^24, r <= 32, p <= 16
    return 128 * r * (n + 2) + 128 * r * p;
}

//! returns the working memory of the KDF of a password hash, which the sandbox memory limit is charged with
//! (qore#8191): scrypt's and Argon2id's; PBKDF2 needs no memory of its own
uint64_t ph_kdf_memory(const PhParams& p) {
    switch (p.alg) {
        case PhAlg::Scrypt:
            return ph_scrypt_memory(static_cast<uint64_t>(1) << p.log_n, static_cast<uint64_t>(p.block_size),
                static_cast<uint64_t>(p.parallelism));
        case PhAlg::Argon2id:
            return static_cast<uint64_t>(p.memory_kib) * 1024;
        default:
            return 0;
    }
}

#ifdef DEBUG
// the algorithms that qore_dbg_password_hash_set_unavailable() made unavailable, a bit for each PhAlg
std::atomic<unsigned> ph_dbg_unavailable{0};
#endif

bool ph_dbg_is_unavailable(PhAlg alg) {
#ifdef DEBUG
    return (ph_dbg_unavailable.load(std::memory_order_acquire) & (1u << static_cast<int>(alg))) != 0;
#else
    (void)alg;
    return false;
#endif
}

//! returns the PhAlg of a PasswordHashAlgorithm value, or -1
int ph_alg_from_name(const QoreString& name) {
    for (int i = 0; i < PH_ALG_COUNT; ++i) {
        if (name.size() == strlen(ph_alg_names[i]) && !strcmp(name.c_str(), ph_alg_names[i])) {
            return i;
        }
    }
    return -1;
}

struct EvpKdfDeleter {
    void operator()(EVP_KDF* kdf) const {
        EVP_KDF_free(kdf);
    }
};

struct EvpKdfCtxDeleter {
    void operator()(EVP_KDF_CTX* ctx) const {
        EVP_KDF_CTX_free(ctx);
    }
};

struct EvpMdDeleter {
    void operator()(EVP_MD* md) const {
        EVP_MD_free(md);
    }
};

typedef std::unique_ptr<EVP_KDF, EvpKdfDeleter> kdf_ptr_t;
typedef std::unique_ptr<EVP_KDF_CTX, EvpKdfCtxDeleter> kdf_ctx_ptr_t;

//! fetches a KDF without leaving errors in the thread's OpenSSL error queue; nullptr if it is unavailable
kdf_ptr_t ph_fetch_kdf(const char* name) {
    ERR_set_mark();
    kdf_ptr_t kdf(EVP_KDF_fetch(nullptr, name, nullptr));
    ERR_pop_to_mark();
    return kdf;
}

//! returns true if the digest can be fetched, without leaving errors in the OpenSSL error queue
bool ph_have_digest(const char* name) {
    ERR_set_mark();
    std::unique_ptr<EVP_MD, EvpMdDeleter> md(EVP_MD_fetch(nullptr, name, nullptr));
    ERR_pop_to_mark();
    return md ? true : false;
}

const char* ph_kdf_name(PhAlg alg) {
    switch (alg) {
        case PhAlg::Argon2id: return "ARGON2ID";
        case PhAlg::Scrypt: return "SCRYPT";
        case PhAlg::Pbkdf2Sha256:
        case PhAlg::Pbkdf2Sha512: return "PBKDF2";
        case PhAlg::Bcrypt: break;
    }
    return nullptr;
}

const char* ph_pbkdf2_digest(PhAlg alg) {
    assert(ph_is_pbkdf2(alg));
    return alg == PhAlg::Pbkdf2Sha256 ? "SHA2-256" : "SHA2-512";
}

//! returns true if the algorithm can be used in this process
bool ph_available(PhAlg alg) {
    if (ph_dbg_is_unavailable(alg)) {
        return false;
    }
    if (alg == PhAlg::Bcrypt) {
        // the vendored implementation
        return true;
    }
    if (!ph_fetch_kdf(ph_kdf_name(alg))) {
        return false;
    }
    return !ph_is_pbkdf2(alg) || ph_have_digest(ph_pbkdf2_digest(alg));
}

//! raises an exception with the description of the earliest queued OpenSSL error and clears the error queue
void ph_raise_openssl(const char* err, const char* what, ExceptionSink* xsink) {
    unsigned long e = ERR_get_error();
    char buf[256];
    if (e) {
        ERR_error_string_n(e, buf, sizeof(buf));
    } else {
        strcpy(buf, "unknown error");
    }
    ERR_clear_error();
    xsink->raiseException(err, "%s failed: %s", what, buf);
}

//! derives a key with an OpenSSL KDF
/** @param kdf_name the name of the KDF
    @param available false if the debug hook made the KDF unavailable
    @param unavailable_err the exception to raise if the KDF is unavailable
    @param err the exception to raise if the derivation fails
    @param what a description of the operation for exception messages
*/
int ph_derive(const char* kdf_name, bool available, const char* unavailable_err, const char* err, const char* what,
        const OSSL_PARAM* params, unsigned char* out, size_t out_len, uint64_t memory, ExceptionSink* xsink) {
    kdf_ptr_t kdf;
    if (available) {
        kdf = ph_fetch_kdf(kdf_name);
    }
    if (!kdf) {
        xsink->raiseException(unavailable_err, "the %s KDF is not available in the OpenSSL configuration of this "
            "process", kdf_name);
        return -1;
    }
    kdf_ctx_ptr_t ctx(EVP_KDF_CTX_new(kdf.get()));
    if (!ctx) {
        ph_raise_openssl(err, what, xsink);
        return -1;
    }
    // a derivation cannot be interrupted, so a cancelled thread does not start one
    if (qore_check_cancel(xsink, what)) {
        return -1;
    }
    // the working memory that OpenSSL allocates for the derivation is charged to the sandbox memory limit of the
    // calling code while the derivation runs; a derivation whose memory does not fit is not started (qore#8191)
    QoreSandboxMemoryReservation reservation;
    if (memory && reservation.reserve(static_cast<size_t>(memory), xsink, what)) {
        return -1;
    }
    if (EVP_KDF_derive(ctx.get(), out, out_len, params) <= 0) {
        ph_raise_openssl(err, what, xsink);
        return -1;
    }
    return 0;
}

//! derives the key of a PBKDF2, scrypt or Argon2id password hash
int ph_derive_key(const PhParams& p, const QoreSecureBuffer& pw, const unsigned char* salt, size_t salt_len,
        unsigned char* out, size_t out_len, ExceptionSink* xsink) {
    assert(p.alg != PhAlg::Bcrypt);
    // OpenSSL does not accept a null octet string
    static const unsigned char empty = 0;
    if (!salt) {
        assert(!salt_len);
        salt = &empty;
    }
    OSSL_PARAM params[8];
    int i = 0;
    params[i++] = OSSL_PARAM_construct_octet_string("pass", const_cast<unsigned char*>(pw.data()), pw.size());
    params[i++] = OSSL_PARAM_construct_octet_string("salt", const_cast<unsigned char*>(salt), salt_len);

    uint32_t u1 = 0, u2 = 0, u3 = 0, u4 = 0, u5 = 0;
    uint64_t n = 0, maxmem = 0;
    switch (p.alg) {
        case PhAlg::Argon2id:
            u1 = static_cast<uint32_t>(p.iterations);
            u2 = static_cast<uint32_t>(p.memory_kib);
            u3 = static_cast<uint32_t>(p.parallelism);
            u4 = 1;
            u5 = PH_ARGON2_VERSION;
            params[i++] = OSSL_PARAM_construct_uint32("iter", &u1);
            params[i++] = OSSL_PARAM_construct_uint32("memcost", &u2);
            params[i++] = OSSL_PARAM_construct_uint32("lanes", &u3);
            params[i++] = OSSL_PARAM_construct_uint32("threads", &u4);
            params[i++] = OSSL_PARAM_construct_uint32("version", &u5);
            break;
        case PhAlg::Scrypt:
            n = static_cast<uint64_t>(1) << p.log_n;
            u1 = static_cast<uint32_t>(p.block_size);
            u2 = static_cast<uint32_t>(p.parallelism);
            // OpenSSL's default limit is 32 MiB, which the default parameters exceed: the cap is always set
            maxmem = PH_SCRYPT_MAX_MEMORY;
            params[i++] = OSSL_PARAM_construct_uint64("n", &n);
            params[i++] = OSSL_PARAM_construct_uint32("r", &u1);
            params[i++] = OSSL_PARAM_construct_uint32("p", &u2);
            params[i++] = OSSL_PARAM_construct_uint64("maxmem_bytes", &maxmem);
            break;
        case PhAlg::Pbkdf2Sha256:
        case PhAlg::Pbkdf2Sha512:
            n = static_cast<uint64_t>(p.iterations);
            params[i++] = OSSL_PARAM_construct_utf8_string("digest", const_cast<char*>(ph_pbkdf2_digest(p.alg)), 0);
            params[i++] = OSSL_PARAM_construct_uint64("iter", &n);
            break;
        case PhAlg::Bcrypt:
            break;
    }
    params[i] = OSSL_PARAM_construct_end();
    assert(i < 8);

    QoreStringMaker what("password hash derivation with %s", ph_alg_name(p.alg));
    return ph_derive(ph_kdf_name(p.alg), !ph_dbg_is_unavailable(p.alg), PH_UNAVAILABLE, PH_ERR, what.c_str(),
        params, out, out_len, ph_kdf_memory(p), xsink);
}

//! copies the password into a secure buffer: a string is converted to UTF-8, a binary value is used as is
/** @param nul_terminate adds a NUL byte after the password (not counted in the size)
*/
//! clears the bytes of a string that this code owns
void ph_cleanse_string(const QoreString& str) {
    if (str.size()) {
        OPENSSL_cleanse(const_cast<char*>(str.c_str()), str.size());
    }
}

//! deletes a string that this code owns after clearing its bytes
struct PhCleansingStringDeleter {
    void operator()(QoreString* str) const {
        ph_cleanse_string(*str);
        delete str;
    }
};

//! copies the bytes of a string or binary value as is into a secure buffer
/** An inline short string is copied by QoreStringValueHelper into a temporary string, which is cleared.  (The
    3-argument q_get_data() must not be used for more than one value at a time: it keeps an inline short string in a
    single thread-local buffer, which the next call overwrites.)
*/
void ph_copy_data(const QoreValue v, QoreSecureBuffer& out) {
    if (v.getType() == NT_BINARY) {
        const BinaryNode* b = v.get<const BinaryNode>();
        out = QoreSecureBuffer(b->size());
        if (b->size()) {
            memcpy(out.data(), b->getPtr(), b->size());
        }
        return;
    }
    assert(v.getType() == NT_STRING);
    QoreStringValueHelper str(v);
    out = QoreSecureBuffer(str->size());
    if (str->size()) {
        memcpy(out.data(), str->c_str(), str->size());
    }
    if (str.is_temp()) {
        ph_cleanse_string(**str);
    }
}

int ph_get_password(const QoreValue password, QoreSecureBuffer& out, bool nul_terminate, size_t& len,
        ExceptionSink* xsink) {
    if (password.getType() == NT_BINARY) {
        const BinaryNode* b = password.get<const BinaryNode>();
        len = b->size();
        out = QoreSecureBuffer(len + (nul_terminate ? 1 : 0));
        if (len) {
            memcpy(out.data(), b->getPtr(), len);
        }
    } else {
        assert(password.getType() == NT_STRING);
        // the helper also takes an inline short string, of which it makes a temporary string
        QoreStringValueHelper str(password);
        const QoreString* src = *str;
        // a copy converted to UTF-8 (QoreString::convertEncoding() returns a plain string that the caller owns),
        // cleared when it is deleted, also if an exception is thrown
        std::unique_ptr<QoreString, PhCleansingStringDeleter> converted;
        if (src->getEncoding() != QCS_UTF8) {
            converted.reset(src->QoreString::convertEncoding(QCS_UTF8, xsink));
            if (!converted) {
                assert(*xsink);
                if (str.is_temp()) {
                    ph_cleanse_string(*src);
                }
                return -1;
            }
        }
        const QoreString& utf8 = converted ? *converted : *src;
        len = utf8.size();
        out = QoreSecureBuffer(len + (nul_terminate ? 1 : 0));
        if (len) {
            memcpy(out.data(), utf8.c_str(), len);
        }
        // clear the temporary copy of an inline short string (the converted copy is cleared by its deleter)
        if (str.is_temp()) {
            ph_cleanse_string(*src);
        }
    }
    if (nul_terminate) {
        out.data()[len] = '\0';
    }
    return 0;
}

// the standard base64 alphabet; passlib's "ab64" (PBKDF2) uses '.' instead of '+'
constexpr char ph_b64_std[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr char ph_b64_ab64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789./";
// bcrypt's alphabet
constexpr char ph_b64_bcrypt[] = "./ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

//! encodes base64 without padding
void ph_b64_encode(const unsigned char* d, size_t n, const char* alphabet, QoreString& out) {
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (static_cast<uint32_t>(d[i]) << 16) | (static_cast<uint32_t>(d[i + 1]) << 8) | d[i + 2];
        out.concat(alphabet[(v >> 18) & 63]);
        out.concat(alphabet[(v >> 12) & 63]);
        out.concat(alphabet[(v >> 6) & 63]);
        out.concat(alphabet[v & 63]);
    }
    if (n - i == 1) {
        uint32_t v = static_cast<uint32_t>(d[i]) << 16;
        out.concat(alphabet[(v >> 18) & 63]);
        out.concat(alphabet[(v >> 12) & 63]);
    } else if (n - i == 2) {
        uint32_t v = (static_cast<uint32_t>(d[i]) << 16) | (static_cast<uint32_t>(d[i + 1]) << 8);
        out.concat(alphabet[(v >> 18) & 63]);
        out.concat(alphabet[(v >> 12) & 63]);
        out.concat(alphabet[(v >> 6) & 63]);
    }
}

int ph_b64_value(char c, const char* alphabet) {
    if (!c) {
        return -1;
    }
    const char* p = strchr(alphabet, c);
    return p ? static_cast<int>(p - alphabet) : -1;
}

//! decodes unpadded base64 strictly: only the alphabet's characters, a valid length, and zero trailing bits
/** @return 0 with the decoded bytes in \a out, or -1 for an invalid encoding
*/
int ph_b64_decode(const char* s, size_t len, const char* alphabet, QoreSecureBuffer& out) {
    if (len % 4 == 1) {
        return -1;
    }
    size_t olen = len / 4 * 3 + (len % 4 ? len % 4 - 1 : 0);
    QoreSecureBuffer buf(olen);
    size_t o = 0;
    uint32_t acc = 0;
    unsigned bits = 0;
    for (size_t i = 0; i < len; ++i) {
        int v = ph_b64_value(s[i], alphabet);
        if (v < 0) {
            return -1;
        }
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            buf.data()[o++] = static_cast<unsigned char>((acc >> bits) & 0xff);
        }
    }
    // the remaining bits must be zero (canonical encoding)
    if (bits && (acc & ((1u << bits) - 1))) {
        return -1;
    }
    assert(o == olen);
    out = std::move(buf);
    return 0;
}

//! a cursor over a hash string
class PhCursor {
public:
    PhCursor(const char* s, size_t len) : p(s), end(s + len) {
    }

    //! matches a literal and advances
    bool lit(const char* s) {
        size_t l = strlen(s);
        if (static_cast<size_t>(end - p) < l || memcmp(p, s, l)) {
            return false;
        }
        p += l;
        return true;
    }

    //! reads a decimal number: 1 - 10 digits, no sign, no leading zero unless it is "0"
    bool num(int64& v) {
        const char* start = p;
        v = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            if (p - start == 10) {
                return false;
            }
            v = v * 10 + (*p - '0');
            ++p;
        }
        if (p == start || (p - start > 1 && *start == '0')) {
            return false;
        }
        return true;
    }

    //! reads a field up to the next '$' or the end
    void field(const char*& start, size_t& len) {
        start = p;
        while (p < end && *p != '$') {
            ++p;
        }
        len = p - start;
    }

    bool atEnd() const {
        return p == end;
    }

private:
    const char* p;
    const char* end;
};

//! a parsed hash string
struct PhStored {
    PhParams params;
    //! the decoded salt (not bcrypt)
    QoreSecureBuffer salt;
    //! the decoded key (not bcrypt)
    QoreSecureBuffer key;
    //! the hash string, in UTF-8 (bcrypt: compared to the computed one)
    std::string text;
};

int ph_malformed(const char* what, ExceptionSink* xsink) {
    xsink->raiseException(PH_ERR, "malformed password hash string: %s", what);
    return -1;
}

//! checks one parameter against its range
int ph_check_range(const char* name, int64 v, int64 min, int64 max, PhAlg alg, bool stored, ExceptionSink* xsink) {
    if (v >= min && v <= max) {
        return 0;
    }
    if (stored) {
        xsink->raiseException(PH_ERR, "the %s value " QLLD " of the stored %s hash is out of the accepted range "
            QLLD " - " QLLD, name, v, ph_alg_name(alg), min, max);
    } else {
        xsink->raiseException(PH_ERR, "%s " QLLD " is out of the range of %s: " QLLD " - " QLLD, name, v,
            ph_alg_name(alg), min, max);
    }
    return -1;
}

//! checks the parameters of a hash to compute (stored = false) or of a stored hash (stored = true)
/** the upper bounds are the same in both cases; see design/password-hashing.md
*/
int ph_check_params(const PhParams& p, bool stored, ExceptionSink* xsink) {
    int64 min_salt = stored ? PH_MIN_SALT_STORED : PH_MIN_SALT_HASH;
    switch (p.alg) {
        case PhAlg::Argon2id:
            if (ph_check_range("iterations", p.iterations, PH_ARGON2_MIN_T, PH_ARGON2_MAX_T, p.alg, stored, xsink)
                || ph_check_range("parallelism", p.parallelism, PH_MIN_P, PH_MAX_P, p.alg, stored, xsink)
                || ph_check_range("memory_kib", p.memory_kib, 8 * p.parallelism, PH_ARGON2_MAX_M, p.alg, stored,
                    xsink)
                || ph_check_range("salt_length", p.salt_length, stored ? PH_ARGON2_MIN_SALT : PH_MIN_SALT_HASH,
                    PH_MAX_SALT, p.alg, stored, xsink)
                || ph_check_range("key_length", p.key_length, PH_MIN_KEY, PH_MAX_KEY, p.alg, stored, xsink)) {
                return -1;
            }
            return 0;
        case PhAlg::Scrypt: {
            if (ph_check_range("log_n", p.log_n, PH_SCRYPT_MIN_LN, PH_SCRYPT_MAX_LN, p.alg, stored, xsink)
                || ph_check_range("block_size", p.block_size, PH_SCRYPT_MIN_R, PH_SCRYPT_MAX_R, p.alg, stored,
                    xsink)
                || ph_check_range("parallelism", p.parallelism, PH_MIN_P, PH_MAX_P, p.alg, stored, xsink)
                || ph_check_range("salt_length", p.salt_length, min_salt, PH_MAX_SALT, p.alg, stored, xsink)
                || ph_check_range("key_length", p.key_length, PH_MIN_KEY, PH_MAX_KEY, p.alg, stored, xsink)) {
                return -1;
            }
            // RFC 7914: N < 2^(128 * r / 8)
            if (p.log_n >= 16 * p.block_size) {
                xsink->raiseException(PH_ERR, "scrypt log_n " QLLD " must be less than 16 * block_size (" QLLD ")%s",
                    p.log_n, 16 * p.block_size, stored ? " in the stored hash" : "");
                return -1;
            }
            uint64_t mem = ph_scrypt_memory(static_cast<uint64_t>(1) << p.log_n, p.block_size, p.parallelism);
            if (mem > static_cast<uint64_t>(PH_SCRYPT_MAX_MEMORY)) {
                xsink->raiseException(PH_ERR, "scrypt parameters log_n " QLLD ", block_size " QLLD ", parallelism "
                    QLLD "%s need %llu bytes of memory, more than the maximum of " QLLD " bytes", p.log_n,
                    p.block_size, p.parallelism, stored ? " of the stored hash" : "",
                    static_cast<unsigned long long>(mem),
                    PH_SCRYPT_MAX_MEMORY);
                return -1;
            }
            return 0;
        }
        case PhAlg::Bcrypt:
            return ph_check_range("cost", p.cost, PH_BCRYPT_MIN_COST, PH_BCRYPT_MAX_COST, p.alg, stored, xsink);
        case PhAlg::Pbkdf2Sha256:
        case PhAlg::Pbkdf2Sha512:
            if (ph_check_range("iterations", p.iterations, stored ? PH_PBKDF2_MIN_ITER_STORED
                    : PH_PBKDF2_MIN_ITER_HASH, QORE_PBKDF2_MAX_ITERATIONS, p.alg, stored, xsink)
                || ph_check_range("salt_length", p.salt_length, min_salt, PH_MAX_SALT, p.alg, stored, xsink)
                || ph_check_range("key_length", p.key_length, PH_MIN_KEY, PH_MAX_KEY, p.alg, stored, xsink)) {
                return -1;
            }
            return 0;
    }
    assert(false);
    return -1;
}

//! returns the parameters for hashing: the defaults with the given options
int ph_get_params(const QoreString& algorithm, const QoreHashNode* options, PhParams& p, ExceptionSink* xsink) {
    int a = ph_alg_from_name(algorithm);
    if (a < 0) {
        // the enum type allows only its values
        xsink->raiseException(PH_ERR, "unknown password hash algorithm '%s'", algorithm.c_str());
        return -1;
    }
    PhAlg alg = static_cast<PhAlg>(a);
    p = ph_defaults(alg);
    if (!options) {
        return 0;
    }
    unsigned allowed = ph_alg_opts(alg);
    for (const PhOptDesc& d : ph_opts) {
        QoreValue v = options->getKeyValue(d.key);
        if (v.isNothing()) {
            continue;
        }
        if (!(allowed & d.opt)) {
            xsink->raiseException(PH_ERR, "option '%s' does not apply to the %s algorithm", d.key, ph_alg_name(alg));
            return -1;
        }
        p.*(d.field) = v.getAsBigInt();
    }
    return ph_check_params(p, false, xsink);
}

//! parses a bcrypt hash string strictly
int ph_parse_bcrypt(const char* s, size_t len, PhStored& out, ExceptionSink* xsink) {
    // "$2?$cc$" + 22 salt characters + 31 hash characters
    if (len != QORE_BCRYPT_HASH_LEN) {
        return ph_malformed("a bcrypt hash has 60 characters", xsink);
    }
    if (s[4] < '0' || s[4] > '9' || s[5] < '0' || s[5] > '9' || s[6] != '$') {
        return ph_malformed("the bcrypt cost must have two digits", xsink);
    }
    for (size_t i = 7; i < QORE_BCRYPT_HASH_LEN; ++i) {
        if (ph_b64_value(s[i], ph_b64_bcrypt) < 0) {
            return ph_malformed("invalid character in the bcrypt salt or hash", xsink);
        }
    }
    // the last salt character holds 2 bits and the last hash character 4 bits; the others must be zero (as
    // crypt_blowfish writes them), or the computed hash string would differ from the stored one
    if (ph_b64_value(s[7 + 21], ph_b64_bcrypt) & 0x0f) {
        return ph_malformed("non-canonical bcrypt salt", xsink);
    }
    if (ph_b64_value(s[QORE_BCRYPT_HASH_LEN - 1], ph_b64_bcrypt) & 0x03) {
        return ph_malformed("non-canonical bcrypt hash", xsink);
    }
    out.params.alg = PhAlg::Bcrypt;
    out.params.cost = (s[4] - '0') * 10 + (s[5] - '0');
    out.params.salt_length = QORE_BCRYPT_SALT_LEN;
    return ph_check_params(out.params, true, xsink);
}

//! decodes the salt and key fields and sets their lengths in the parameters
int ph_parse_salt_key(PhCursor& c, const char* alphabet, PhStored& out, ExceptionSink* xsink) {
    const char* f;
    size_t flen;
    if (!c.lit("$")) {
        return ph_malformed("missing salt", xsink);
    }
    c.field(f, flen);
    // bounded before decoding (the decoded size is at most 3/4 of the encoded one)
    if (flen > static_cast<size_t>(PH_MAX_SALT) * 2 || ph_b64_decode(f, flen, alphabet, out.salt)) {
        return ph_malformed("invalid salt encoding", xsink);
    }
    if (!c.lit("$")) {
        return ph_malformed("missing hash", xsink);
    }
    c.field(f, flen);
    if (!flen) {
        return ph_malformed("empty hash", xsink);
    }
    if (flen > static_cast<size_t>(PH_MAX_KEY) * 2 || ph_b64_decode(f, flen, alphabet, out.key)) {
        return ph_malformed("invalid hash encoding", xsink);
    }
    if (!c.atEnd()) {
        return ph_malformed("unexpected data after the hash", xsink);
    }
    out.params.salt_length = out.salt.size();
    out.params.key_length = out.key.size();
    return 0;
}

//! parses a hash string; the parameters are checked against the accepted ranges
int ph_parse(const QoreString& hash, PhStored& out, ExceptionSink* xsink) {
    TempEncodingHelper str(hash, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    size_t len = str->size();
    const char* s = str->c_str();
    if (len > PH_MAX_HASH_STRING_LEN) {
        return ph_malformed("too long", xsink);
    }
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = static_cast<unsigned char>(s[i]);
        if (ch < 0x21 || ch > 0x7e) {
            return ph_malformed("invalid character", xsink);
        }
    }
    out.text.assign(s, len);

    PhCursor c(s, len);
    if (c.lit("$argon2id$")) {
        out.params.alg = PhAlg::Argon2id;
        if (!c.lit("v=19$")) {
            return ph_malformed("only Argon2 version 19 (v=19) is supported", xsink);
        }
        if (!c.lit("m=") || !c.num(out.params.memory_kib) || !c.lit(",t=") || !c.num(out.params.iterations)
            || !c.lit(",p=") || !c.num(out.params.parallelism)) {
            return ph_malformed("invalid Argon2 parameters; expecting m=<memory>,t=<iterations>,p=<parallelism>",
                xsink);
        }
        if (ph_parse_salt_key(c, ph_b64_std, out, xsink)) {
            return -1;
        }
    } else if (c.lit("$scrypt$")) {
        out.params.alg = PhAlg::Scrypt;
        if (!c.lit("ln=") || !c.num(out.params.log_n) || !c.lit(",r=") || !c.num(out.params.block_size)
            || !c.lit(",p=") || !c.num(out.params.parallelism)) {
            return ph_malformed("invalid scrypt parameters; expecting ln=<log2(N)>,r=<block size>,p=<parallelism>",
                xsink);
        }
        if (ph_parse_salt_key(c, ph_b64_std, out, xsink)) {
            return -1;
        }
    } else if (c.lit("$pbkdf2-sha256$") || c.lit("$pbkdf2-sha512$")) {
        // "$pbkdf2-sha256$" or "$pbkdf2-sha512$": the first digit of the digest size tells them apart
        out.params.alg = s[11] == '2' ? PhAlg::Pbkdf2Sha256 : PhAlg::Pbkdf2Sha512;
        if (!c.num(out.params.iterations)) {
            return ph_malformed("invalid PBKDF2 iteration count", xsink);
        }
        if (ph_parse_salt_key(c, ph_b64_ab64, out, xsink)) {
            return -1;
        }
    } else if (c.lit("$2a$") || c.lit("$2b$") || c.lit("$2y$")) {
        return ph_parse_bcrypt(s, len, out, xsink);
    } else if (c.lit("$2x$")) {
        xsink->raiseException(PH_ERR, "unsupported password hash: the bcrypt $2x$ variant is the output of a buggy "
            "implementation and is not supported");
        return -1;
    } else if (c.lit("$argon2i$") || c.lit("$argon2d$")) {
        xsink->raiseException(PH_ERR, "unsupported password hash: only the argon2id variant of Argon2 is supported");
        return -1;
    } else {
        return ph_malformed("unrecognized format", xsink);
    }
    return ph_check_params(out.params, true, xsink);
}

//! computes a bcrypt hash string into out (QORE_BCRYPT_HASH_LEN + 1 bytes)
int ph_bcrypt(const QoreSecureBuffer& pw, const char* setting, QoreSecureBuffer& out, ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "password hash derivation with bcrypt")) {
        return -1;
    }
    out = QoreSecureBuffer(QORE_BCRYPT_HASH_LEN + 1);
    if (qore_bcrypt_hash(pw.c_data(), setting, out.c_data(), static_cast<int>(out.size()))) {
        xsink->raiseException(PH_ERR, "bcrypt failed: invalid setting or failed self-test");
        return -1;
    }
    return 0;
}

//! raises PASSWORD-HASH-UNAVAILABLE if the algorithm cannot be used
int ph_check_available(PhAlg alg, ExceptionSink* xsink) {
    if (ph_available(alg)) {
        return 0;
    }
    xsink->raiseException(PH_UNAVAILABLE, "the %s password hash algorithm is not available in the OpenSSL "
        "configuration of this process; see get_password_hash_algorithms()", ph_alg_name(alg));
    return -1;
}

//! makes the hash string of a derived key
QoreStringNode* ph_format(const PhParams& p, const unsigned char* salt, const unsigned char* key) {
    SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
    const char* alphabet = ph_b64_std;
    switch (p.alg) {
        case PhAlg::Argon2id:
            rv->sprintf("$argon2id$v=19$m=" QLLD ",t=" QLLD ",p=" QLLD "$", p.memory_kib, p.iterations,
                p.parallelism);
            break;
        case PhAlg::Scrypt:
            rv->sprintf("$scrypt$ln=" QLLD ",r=" QLLD ",p=" QLLD "$", p.log_n, p.block_size, p.parallelism);
            break;
        case PhAlg::Pbkdf2Sha256:
        case PhAlg::Pbkdf2Sha512:
            rv->sprintf("$%s$" QLLD "$", ph_alg_name(p.alg), p.iterations);
            alphabet = ph_b64_ab64;
            break;
        case PhAlg::Bcrypt:
            assert(false);
            break;
    }
    ph_b64_encode(salt, p.salt_length, alphabet, **rv);
    rv->concat('$');
    ph_b64_encode(key, p.key_length, alphabet, **rv);
    return rv.release();
}

//! the names of the PasswordHashOptions keys of the parameters of an algorithm, for password_get_info()
QoreHashNode* ph_options_hash(const PhParams& p, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclPasswordHashOptions, xsink), xsink);
    unsigned allowed = ph_alg_opts(p.alg);
    for (const PhOptDesc& d : ph_opts) {
        if (allowed & d.opt) {
            h->setKeyValue(d.key, p.*(d.field), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }
    return h.release();
}
} // namespace

QoreValue qore_password_hash_default_algorithm() {
    assert(enumPasswordHashAlgorithm);
    const QoreEnumMember* m = enumPasswordHashAlgorithm->findMember("Argon2id");
    assert(m);
    return QoreValue::makeEnum(m);
}

QoreStringNode* qore_password_hash(const QoreValue password, const QoreString& algorithm,
        const QoreHashNode* options, ExceptionSink* xsink) {
    PhParams p;
    if (ph_get_params(algorithm, options, p, xsink) || ph_check_available(p.alg, xsink)) {
        return nullptr;
    }

    size_t pw_len;
    QoreSecureBuffer pw;
    if (ph_get_password(password, pw, p.alg == PhAlg::Bcrypt, pw_len, xsink)) {
        return nullptr;
    }

    QoreSecureBuffer salt(p.salt_length);
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) {
        ph_raise_openssl(PH_ERR, "generating the salt with RAND_bytes()", xsink);
        return nullptr;
    }

    if (p.alg == PhAlg::Bcrypt) {
        // bcrypt uses the password as a C string of at most 72 bytes; a password that it would cut is rejected
        if (memchr(pw.data(), 0, pw_len)) {
            xsink->raiseException(PH_ERR, "a bcrypt password cannot contain a NUL character; use argon2id or "
                "scrypt for binary passwords");
            return nullptr;
        }
        if (pw_len > QORE_BCRYPT_MAX_PASSWORD_LEN) {
            xsink->raiseException(PH_ERR, "a bcrypt password can have at most %d bytes (UTF-8); this one has " QLLD
                "; use argon2id or scrypt for longer passwords", static_cast<int>(QORE_BCRYPT_MAX_PASSWORD_LEN),
                static_cast<int64>(pw_len));
            return nullptr;
        }
        char setting[QORE_BCRYPT_SETTING_LEN + 1];
        if (qore_bcrypt_gensalt('b', static_cast<unsigned>(p.cost), salt.data(), setting,
                static_cast<int>(sizeof(setting)))) {
            xsink->raiseException(PH_ERR, "bcrypt salt generation failed");
            return nullptr;
        }
        QoreSecureBuffer out;
        if (ph_bcrypt(pw, setting, out, xsink)) {
            return nullptr;
        }
        return new QoreStringNode(out.c_data(), QORE_BCRYPT_HASH_LEN, QCS_DEFAULT);
    }

    QoreSecureBuffer key(p.key_length);
    if (ph_derive_key(p, pw, salt.data(), salt.size(), key.data(), key.size(), xsink)) {
        return nullptr;
    }
    return ph_format(p, salt.data(), key.data());
}

bool qore_password_verify(const QoreValue password, const QoreString& hash, ExceptionSink* xsink) {
    PhStored st;
    if (ph_parse(hash, st, xsink) || ph_check_available(st.params.alg, xsink)) {
        return false;
    }

    size_t pw_len;
    QoreSecureBuffer pw;
    if (ph_get_password(password, pw, st.params.alg == PhAlg::Bcrypt, pw_len, xsink)) {
        return false;
    }

    if (st.params.alg == PhAlg::Bcrypt) {
        if (memchr(pw.data(), 0, pw_len)) {
            xsink->raiseException(PH_ERR, "a bcrypt password cannot contain a NUL character");
            return false;
        }
        // bcrypt itself uses at most the first 72 bytes (as PHP and the C libraries do)
        if (pw_len > QORE_BCRYPT_MAX_PASSWORD_LEN) {
            pw.data()[QORE_BCRYPT_MAX_PASSWORD_LEN] = '\0';
        }
        QoreSecureBuffer out;
        if (ph_bcrypt(pw, st.text.c_str(), out, xsink)) {
            return false;
        }
        assert(st.text.size() == QORE_BCRYPT_HASH_LEN);
        return !CRYPTO_memcmp(out.data(), st.text.data(), QORE_BCRYPT_HASH_LEN);
    }

    QoreSecureBuffer key(st.key.size());
    if (ph_derive_key(st.params, pw, st.salt.data(), st.salt.size(), key.data(), key.size(), xsink)) {
        return false;
    }
    return !CRYPTO_memcmp(key.data(), st.key.data(), key.size());
}

bool qore_password_needs_rehash(const QoreString& hash, const QoreString& algorithm, const QoreHashNode* options,
        ExceptionSink* xsink) {
    PhParams want;
    if (ph_get_params(algorithm, options, want, xsink)) {
        return false;
    }
    PhStored st;
    if (ph_parse(hash, st, xsink)) {
        return false;
    }
    const PhParams& have = st.params;
    if (have.alg != want.alg) {
        return true;
    }
    unsigned opts = ph_alg_opts(want.alg);
    for (const PhOptDesc& d : ph_opts) {
        if ((opts & d.opt) && have.*(d.field) != want.*(d.field)) {
            return true;
        }
    }
    return false;
}

QoreHashNode* qore_password_get_info(const QoreString& hash, ExceptionSink* xsink) {
    PhStored st;
    if (ph_parse(hash, st, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> opts(ph_options_hash(st.params, xsink), xsink);
    if (!opts) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclPasswordHashInfo, xsink), xsink);
    h->setKeyValue("algorithm", new QoreStringNode(ph_alg_name(st.params.alg)), xsink);
    if (*xsink) {
        return nullptr;
    }
    h->setKeyValue("options", opts.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    return h.release();
}

QoreListNode* qore_get_password_hash_algorithms() {
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
    for (int i = 0; i < PH_ALG_COUNT; ++i) {
        if (ph_available(static_cast<PhAlg>(i))) {
            l->push(new QoreStringNode(ph_alg_names[i]), nullptr);
        }
    }
    return l.release();
}


BinaryNode* qore_scrypt(const QoreValue password, const QoreValue salt, int64 n, int64 r, int64 p,
        int64 key_length, int64 max_memory, ExceptionSink* xsink) {
    static const char* err = "SCRYPT-ERROR";
    if (n < 2 || n > PH_RAW_SCRYPT_MAX_N || (n & (n - 1))) {
        xsink->raiseException(err, "n must be a power of 2 from 2 to " QLLD "; got " QLLD, PH_RAW_SCRYPT_MAX_N, n);
        return nullptr;
    }
    if (r < PH_SCRYPT_MIN_R || r > PH_SCRYPT_MAX_R) {
        xsink->raiseException(err, "r must be from " QLLD " to " QLLD "; got " QLLD, PH_SCRYPT_MIN_R,
            PH_SCRYPT_MAX_R, r);
        return nullptr;
    }
    if (p < PH_MIN_P || p > PH_MAX_P) {
        xsink->raiseException(err, "p must be from " QLLD " to " QLLD "; got " QLLD, PH_MIN_P, PH_MAX_P, p);
        return nullptr;
    }
    if (key_length < 1 || key_length > PH_RAW_SCRYPT_MAX_KEY) {
        xsink->raiseException(err, "key_length must be from 1 to " QLLD "; got " QLLD, PH_RAW_SCRYPT_MAX_KEY,
            key_length);
        return nullptr;
    }
    // RFC 7914: N < 2^(128 * r / 8)
    int log_n = 0;
    while ((static_cast<int64>(1) << log_n) < n) {
        ++log_n;
    }
    if (log_n >= 16 * r) {
        xsink->raiseException(err, "n must be less than 2^(16 * r); got n = " QLLD " with r = " QLLD, n, r);
        return nullptr;
    }
    if (max_memory <= 0) {
        xsink->raiseException(err, "max_memory must be > 0; got " QLLD, max_memory);
        return nullptr;
    }
    uint64_t mem = ph_scrypt_memory(n, r, p);
    if (mem > static_cast<uint64_t>(max_memory)) {
        xsink->raiseException(err, "the parameters need %llu bytes of memory, more than max_memory (" QLLD ")",
            static_cast<unsigned long long>(mem), max_memory);
        return nullptr;
    }

    // copies of the password and salt (bytes as is, like pbkdf2()), cleared when they go out of scope
    QoreSecureBuffer pass_buf, salt_buf;
    ph_copy_data(password, pass_buf);
    ph_copy_data(salt, salt_buf);

    uint64_t n_val = static_cast<uint64_t>(n);
    uint32_t r_val = static_cast<uint32_t>(r);
    uint32_t p_val = static_cast<uint32_t>(p);
    uint64_t maxmem = static_cast<uint64_t>(max_memory);
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_octet_string("pass", pass_buf.data(), pass_buf.size()),
        OSSL_PARAM_construct_octet_string("salt", salt_buf.data(), salt_buf.size()),
        OSSL_PARAM_construct_uint64("n", &n_val),
        OSSL_PARAM_construct_uint32("r", &r_val),
        OSSL_PARAM_construct_uint32("p", &p_val),
        OSSL_PARAM_construct_uint64("maxmem_bytes", &maxmem),
        OSSL_PARAM_construct_end(),
    };

    // the key is derived into a secure buffer, so that nothing is left behind if the derivation fails
    QoreSecureBuffer key(key_length);
    if (ph_derive("SCRYPT", !ph_dbg_is_unavailable(PhAlg::Scrypt), err, err, "scrypt key derivation", params,
            key.data(), key.size(), mem, xsink)) {
        return nullptr;
    }
    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    rv->append(key.data(), key.size());
    return rv.release();
}

BinaryNode* qore_argon2id(const QoreValue password, const QoreValue salt, int64 iterations, int64 memory_kib,
        int64 parallelism, int64 key_length, const QoreValue secret, const QoreValue ad, ExceptionSink* xsink) {
    static const char* err = "ARGON2-ERROR";
    if (iterations < PH_ARGON2_MIN_T || iterations > PH_ARGON2_MAX_T) {
        xsink->raiseException(err, "iterations must be from " QLLD " to " QLLD "; got " QLLD, PH_ARGON2_MIN_T,
            PH_ARGON2_MAX_T, iterations);
        return nullptr;
    }
    if (parallelism < PH_MIN_P || parallelism > PH_MAX_P) {
        xsink->raiseException(err, "parallelism must be from " QLLD " to " QLLD "; got " QLLD, PH_MIN_P, PH_MAX_P,
            parallelism);
        return nullptr;
    }
    if (memory_kib < 8 * parallelism || memory_kib > PH_ARGON2_MAX_M) {
        xsink->raiseException(err, "memory_kib must be from 8 * parallelism (" QLLD ") to " QLLD "; got " QLLD,
            8 * parallelism, PH_ARGON2_MAX_M, memory_kib);
        return nullptr;
    }
    if (key_length < PH_RAW_ARGON2_MIN_KEY || key_length > PH_RAW_ARGON2_MAX_KEY) {
        xsink->raiseException(err, "key_length must be from " QLLD " to " QLLD "; got " QLLD,
            PH_RAW_ARGON2_MIN_KEY, PH_RAW_ARGON2_MAX_KEY, key_length);
        return nullptr;
    }

    // copies of the inputs (bytes as is, like pbkdf2()), cleared when they go out of scope
    QoreSecureBuffer pass_buf, salt_buf, secret_buf, ad_buf;
    ph_copy_data(password, pass_buf);
    ph_copy_data(salt, salt_buf);
    if (salt_buf.size() < static_cast<size_t>(PH_ARGON2_MIN_SALT)) {
        xsink->raiseException(err, "the salt must have at least " QLLD " bytes; got " QLLD, PH_ARGON2_MIN_SALT,
            static_cast<int64>(salt_buf.size()));
        return nullptr;
    }

    uint32_t iter_val = static_cast<uint32_t>(iterations);
    uint32_t mem_val = static_cast<uint32_t>(memory_kib);
    uint32_t lanes_val = static_cast<uint32_t>(parallelism);
    uint32_t threads_val = 1;
    uint32_t version_val = PH_ARGON2_VERSION;
    OSSL_PARAM params[10];
    int i = 0;
    params[i++] = OSSL_PARAM_construct_octet_string("pass", pass_buf.data(), pass_buf.size());
    params[i++] = OSSL_PARAM_construct_octet_string("salt", salt_buf.data(), salt_buf.size());
    params[i++] = OSSL_PARAM_construct_uint32("iter", &iter_val);
    params[i++] = OSSL_PARAM_construct_uint32("memcost", &mem_val);
    params[i++] = OSSL_PARAM_construct_uint32("lanes", &lanes_val);
    params[i++] = OSSL_PARAM_construct_uint32("threads", &threads_val);
    params[i++] = OSSL_PARAM_construct_uint32("version", &version_val);
    if (!secret.isNothing()) {
        ph_copy_data(secret, secret_buf);
        params[i++] = OSSL_PARAM_construct_octet_string("secret", secret_buf.data(), secret_buf.size());
    }
    if (!ad.isNothing()) {
        ph_copy_data(ad, ad_buf);
        params[i++] = OSSL_PARAM_construct_octet_string("ad", ad_buf.data(), ad_buf.size());
    }
    params[i] = OSSL_PARAM_construct_end();
    assert(i < 10);

    QoreSecureBuffer key(key_length);
    if (ph_derive("ARGON2ID", !ph_dbg_is_unavailable(PhAlg::Argon2id), err, err, "argon2id key derivation", params,
            key.data(), key.size(), static_cast<uint64_t>(memory_kib) * 1024, xsink)) {
        return nullptr;
    }
    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    rv->append(key.data(), key.size());
    return rv.release();
}

#ifdef DEBUG
void qore_dbg_password_hash_set_unavailable(const QoreListNode* algorithms, ExceptionSink* xsink) {
    unsigned mask = 0;
    if (algorithms) {
        ConstListIterator li(algorithms);
        while (li.next()) {
            QoreStringValueHelper name(li.getValue());
            int a = ph_alg_from_name(**name);
            if (a < 0) {
                xsink->raiseException(PH_ERR, "unknown password hash algorithm '%s'", name->c_str());
                return;
            }
            mask |= (1u << a);
        }
    }
    ph_dbg_unavailable.store(mask, std::memory_order_release);
}
#endif
