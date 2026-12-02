/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePasswordHash.h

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

#ifndef _QORE_INTERN_QOREPASSWORDHASH_H
#define _QORE_INTERN_QOREPASSWORDHASH_H

#include <cstddef>

// password hashing (password_hash(), password_verify(), ...) and the raw scrypt() and argon2id() KDFs; see
// design/password-hashing.md

class QoreEnumDecl;
class TypedHashDecl;
class QoreNamespace;

//! the PasswordHashOptions hashdecl
DLLLOCAL extern const TypedHashDecl* hashdeclPasswordHashOptions;
//! the PasswordHashInfo hashdecl
DLLLOCAL extern const TypedHashDecl* hashdeclPasswordHashInfo;
//! the PasswordHashAlgorithm enum
DLLLOCAL extern const QoreEnumDecl* enumPasswordHashAlgorithm;

// generated from lib/ql_crypto.qpp
DLLLOCAL TypedHashDecl* init_hashdecl_PasswordHashOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_PasswordHashInfo(QoreNamespace& ns);
DLLLOCAL QoreEnumDecl* init_enum_PasswordHashAlgorithm(QoreNamespace& ns);

//! a fixed-size byte buffer for secrets that is cleared with OPENSSL_cleanse() when it is destroyed
/** It is never resized, so no copy of its contents is left behind in freed memory.
*/
class QoreSecureBuffer {
public:
    //! creates an empty buffer
    DLLLOCAL QoreSecureBuffer() = default;

    //! creates a buffer of the given size; the contents are zeroed
    /** @throw std::bad_alloc if the memory cannot be allocated
    */
    DLLLOCAL explicit QoreSecureBuffer(size_t size);

    DLLLOCAL QoreSecureBuffer(const QoreSecureBuffer&) = delete;
    DLLLOCAL QoreSecureBuffer& operator=(const QoreSecureBuffer&) = delete;

    DLLLOCAL QoreSecureBuffer(QoreSecureBuffer&& old) noexcept : buf(old.buf), len(old.len) {
        old.buf = nullptr;
        old.len = 0;
    }

    DLLLOCAL QoreSecureBuffer& operator=(QoreSecureBuffer&& old) noexcept;

    //! clears and frees the buffer
    DLLLOCAL ~QoreSecureBuffer() {
        clear();
    }

    //! clears and frees the buffer; the buffer is then empty
    DLLLOCAL void clear() noexcept;

    //! returns a pointer to the bytes
    DLLLOCAL unsigned char* data() {
        return buf;
    }

    //! returns a pointer to the bytes
    DLLLOCAL const unsigned char* data() const {
        return buf;
    }

    //! returns the bytes as chars
    DLLLOCAL char* c_data() {
        return reinterpret_cast<char*>(buf);
    }

    //! returns the bytes as chars
    DLLLOCAL const char* c_data() const {
        return reinterpret_cast<const char*>(buf);
    }

    //! returns the size of the buffer
    DLLLOCAL size_t size() const {
        return len;
    }

private:
    unsigned char* buf = nullptr;
    size_t len = 0;
};

//! returns an owned PasswordHashAlgorithm::Argon2id enum value: the default argument of password_hash() and
//! password_needs_rehash()
DLLLOCAL QoreValue qore_password_hash_default_algorithm();

//! hashes a password; implements Qore::password_hash()
/** @param password a string (converted to UTF-8) or binary value
    @param algorithm the value of a PasswordHashAlgorithm member
    @param options an optional PasswordHashOptions hash
    @param xsink for Qore-language exceptions

    @return the hash string; nullptr if an exception was raised
*/
DLLLOCAL QoreStringNode* qore_password_hash(const QoreValue password, const QoreString& algorithm,
        const QoreHashNode* options, ExceptionSink* xsink);

//! verifies a password against a stored hash; implements Qore::password_verify()
/** @return true if the password matches, false if not or if an exception was raised
*/
DLLLOCAL bool qore_password_verify(const QoreValue password, const QoreString& hash, ExceptionSink* xsink);

//! returns true if the hash does not use the given algorithm and parameters; implements
//! Qore::password_needs_rehash()
DLLLOCAL bool qore_password_needs_rehash(const QoreString& hash, const QoreString& algorithm,
        const QoreHashNode* options, ExceptionSink* xsink);

//! returns a PasswordHashInfo hash for the hash string; implements Qore::password_get_info()
DLLLOCAL QoreHashNode* qore_password_get_info(const QoreString& hash, ExceptionSink* xsink);

//! returns the list of the algorithms that can be used in this process; implements
//! Qore::get_password_hash_algorithms()
DLLLOCAL QoreListNode* qore_get_password_hash_algorithms();

//! derives a key with scrypt (RFC 7914); implements Qore::scrypt()
DLLLOCAL BinaryNode* qore_scrypt(const QoreValue password, const QoreValue salt, int64 n, int64 r, int64 p,
        int64 key_length, int64 max_memory, ExceptionSink* xsink);

//! derives a key with Argon2id (RFC 9106); implements Qore::argon2id()
DLLLOCAL BinaryNode* qore_argon2id(const QoreValue password, const QoreValue salt, int64 iterations,
        int64 memory_kib, int64 parallelism, int64 key_length, const QoreValue secret, const QoreValue ad,
        ExceptionSink* xsink);

//! the maximum number of iterations of pbkdf2(), password_hash() and a stored PBKDF2 hash
constexpr int64 QORE_PBKDF2_MAX_ITERATIONS = 100000000;

#ifdef DEBUG
//! debug builds: makes the given algorithms unavailable, as with an OpenSSL configuration without them
/** @param algorithms the PasswordHashAlgorithm values to make unavailable; an empty list makes all available again
    @param xsink raises PASSWORD-HASH-ERROR for an unknown algorithm name

    \c "scrypt" also makes scrypt() fail and \c "argon2id" argon2id(), as their KDFs are then unavailable.
*/
DLLLOCAL void qore_dbg_password_hash_set_unavailable(const QoreListNode* algorithms, ExceptionSink* xsink);
#endif

#endif
