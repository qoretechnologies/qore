/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreBcrypt.h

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

#ifndef _QORE_INTERN_QOREBCRYPT_H
#define _QORE_INTERN_QOREBCRYPT_H

#include <cstddef>

// the interface of the vendored Openwall crypt_blowfish 1.3 (include/qore/intern/crypt_blowfish/), compiled in
// lib/QoreBcrypt.cpp with internal names; see design/password-hashing.md

//! the size of a bcrypt hash string: "$2b$cc$" + 22 salt characters + 31 hash characters
constexpr size_t QORE_BCRYPT_HASH_LEN = 7 + 22 + 31;

//! the size of a bcrypt setting string: "$2b$cc$" + 22 salt characters
constexpr size_t QORE_BCRYPT_SETTING_LEN = 7 + 22;

//! the size of the raw bcrypt salt in bytes
constexpr size_t QORE_BCRYPT_SALT_LEN = 16;

//! the number of password bytes that bcrypt uses
constexpr size_t QORE_BCRYPT_MAX_PASSWORD_LEN = 72;

//! computes a bcrypt hash
/** @param key the password as a NUL-terminated string; bcrypt uses at most its first 72 bytes
    @param setting the setting: a bcrypt hash string or its first QORE_BCRYPT_SETTING_LEN characters
    @param output the buffer for the hash string
    @param size the size of \a output; must be at least QORE_BCRYPT_HASH_LEN + 1

    @return 0 for success (\a output holds the NUL-terminated hash string), -1 if the setting is invalid, the buffer
    is too small or the implementation's self-test failed

    The function keeps all of its state in its own stack frame and in \a output; it is thread safe.
*/
DLLLOCAL int qore_bcrypt_hash(const char* key, const char* setting, char* output, int size);

//! makes a bcrypt setting string from a prefix, a cost and 16 random bytes
/** @param prefix_char the prefix character: \c 'a', \c 'b' or \c 'y'
    @param cost the cost (log2 of the rounds): 4 - 31
    @param salt the 16 bytes of the salt
    @param output the buffer for the setting
    @param size the size of \a output; must be at least QORE_BCRYPT_SETTING_LEN + 1

    @return 0 for success, -1 for invalid arguments
*/
DLLLOCAL int qore_bcrypt_gensalt(char prefix_char, unsigned cost, const unsigned char* salt, char* output, int size);

#endif
