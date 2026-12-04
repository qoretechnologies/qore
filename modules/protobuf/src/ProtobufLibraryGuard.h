/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ProtobufLibraryGuard.h the check for another protobuf library in the process (qore#8402) */
/*
    Qore protobuf module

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
*/

#ifndef _QORE_PROTOBUF_LIBRARY_GUARD_H
#define _QORE_PROTOBUF_LIBRARY_GUARD_H

#include <qore/Qore.h>

//! Raises PROTOBUF-LIBRARY-CONFLICT if another version of the protobuf library is loaded in the process
/** libprotobuf does not version its symbols, so when two versions are loaded in one process, the code of one version
    runs on the objects of the other, unless the module's own libraries are isolated from the process (see
    QORE_MODULE_ISOLATED_DEPENDENCIES; Linux with glibc only).  The libraries are told apart by the version in their
    file names: \c libprotobuf.so.<version> and \c libprotobuf-lite.so.<version>, or \c libprotobuf.<version>.dylib and
    \c libprotobuf-lite.<version>.dylib, after symbolic links are resolved.

    @param xsink for the exception

    @return 0 if no other version of the library is loaded, or the module's libraries are isolated from it; -1 if an
    exception was raised
*/
DLLLOCAL int protobuf_check_library_conflict(ExceptionSink* xsink);

#endif
