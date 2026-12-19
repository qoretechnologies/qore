/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreValgrind.h

    detection of a run under Valgrind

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

#ifndef _QORE_INTERN_QOREVALGRIND_H
#define _QORE_INTERN_QOREVALGRIND_H

#include <qore/Qore.h>

#include <cstring>

#ifdef HAVE_VALGRIND_VALGRIND_H
#include <valgrind/valgrind.h>
#endif

//! Returns true when the current process is running under any Valgrind tool (qore#8475)
/** Uses RUNNING_ON_VALGRIND where <valgrind/valgrind.h> is available, and on Linux also checks LD_PRELOAD for
    Valgrind's preload library, which also detects Valgrind in builds without that header; there is no other fallback
    (macOS Valgrind uses DYLD_INSERT_LIBRARIES, which is not checked)
*/
DLLLOCAL inline bool qore_running_under_valgrind() {
#ifdef HAVE_VALGRIND_VALGRIND_H
    if (RUNNING_ON_VALGRIND) {
        return true;
    }
#endif
#ifdef __linux__
    // Valgrind's launcher prepends vgpreload_core-<arch>-linux.so to LD_PRELOAD
    QoreEnvironmentValue preload_holder("LD_PRELOAD");
    const char* preload = preload_holder.c_str();
    if (preload && std::strstr(preload, "vgpreload_core-")) {
        return true;
    }
#endif
    return false;
}

#endif
