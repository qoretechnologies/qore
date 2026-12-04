/*
    qore_aot_runtime_identity.cpp

    Defines the AOT runtime identity and the builtin API identity of this libqore build.

    The AOT runtime identity is generated at build time by cmake/QoreWriteAOTRuntimeIdentity.cmake from the qcc
    format fingerprint, and the builtin API identity by cmake/QoreWriteBuiltinApiIdentity.cmake from the API metadata
    of libqore's qpp files (qore#7183); this file is compiled as a separate translation unit so that an identity
    change only recompiles this tiny file, not the entire single-compilation-unit build.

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

#include "qore/intern/qore_aot_runtime_identity.h"
#include "qore/intern/qore_builtin_api_identity.h"

// The loader and RPM generator read this same value. An allocated, read-only
// ELF section survives normal stripping and can be inspected without dlopen().
#ifdef __ELF__
static const char qore_aot_runtime_identity_data[]
    __attribute__((section(".qore.aot.runtime.v1"), aligned(1))) = QORE_AOT_RUNTIME_IDENTITY;
#else
static const char qore_aot_runtime_identity_data[] = QORE_AOT_RUNTIME_IDENTITY;
#endif

extern "C" {
    const char* qore_aot_runtime_identity = qore_aot_runtime_identity_data;
    const char* qore_builtin_api_identity = QORE_BUILTIN_API_IDENTITY;
}
