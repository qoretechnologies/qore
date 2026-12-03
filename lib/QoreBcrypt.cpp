/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreBcrypt.cpp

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

// Compiles the vendored, unmodified Openwall crypt_blowfish 1.3 (include/qore/intern/crypt_blowfish/) once, also in
// the single-compilation-unit build, as C++ in a namespace of its own with internal linkage: its functions are not
// exported from libqore and cannot clash with a C library's functions of the same names (musl, libxcrypt).  The
// file's own macros are removed after it, so that they do not reach the code after it in the single compilation unit.

#include <qore/Qore.h>
#include "qore/intern/QoreBcrypt.h"

// the headers that crypt_blowfish.c includes, included here outside the namespace first so that their include guards
// keep them out of it
#include <string.h>
#include <errno.h>

// on 32-bit x86, crypt_blowfish.c would use its assembly implementation (x86.S, not vendored); the portable C code
// is used on every platform
#ifdef __i386__
#define QORE_BCRYPT_I386_SAVED
#undef __i386__
#endif

namespace qore_crypt_blowfish {
namespace {
#include "qore/intern/crypt_blowfish/crypt_blowfish.c"
}
}

#ifdef QORE_BCRYPT_I386_SAVED
#define __i386__ 1
#undef QORE_BCRYPT_I386_SAVED
#endif

#undef __set_errno
#undef BF_ASM
#undef BF_SCALE
#undef BF_N
#undef BF_safe_atoi64
#undef BF_ROUND
#undef BF_INDEX
#undef BF_ENCRYPT
#undef BF_body
#undef _CRYPT_BLOWFISH_H

int qore_bcrypt_hash(const char* key, const char* setting, char* output, int size) {
    assert(key && setting && output);
    if (size < static_cast<int>(QORE_BCRYPT_HASH_LEN) + 1) {
        return -1;
    }
    // the function sets errno; the caller's errno is kept
    int save_errno = errno;
    char* rv = qore_crypt_blowfish::_crypt_blowfish_rn(key, setting, output, size);
    errno = save_errno;
    return rv ? 0 : -1;
}

int qore_bcrypt_gensalt(char prefix_char, unsigned cost, const unsigned char* salt, char* output, int size) {
    assert(salt && output);
    if (cost < 4 || cost > 31) {
        return -1;
    }
    const char prefix[4] = {'$', '2', prefix_char, '\0'};
    int save_errno = errno;
    char* rv = qore_crypt_blowfish::_crypt_gensalt_blowfish_rn(prefix, cost, reinterpret_cast<const char*>(salt),
        static_cast<int>(QORE_BCRYPT_SALT_LEN), output, size);
    errno = save_errno;
    return rv ? 0 : -1;
}
