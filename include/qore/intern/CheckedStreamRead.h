/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    CheckedStreamRead.h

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

#ifndef _QORE_INTERN_CHECKEDSTREAMREAD_H
#define _QORE_INTERN_CHECKEDSTREAMREAD_H

#include "qore/InputStream.h"

//! Reads from a stream into a buffer with room for \a limit bytes, and checks the number of bytes that were read
/** The caller adds this number to the size of its data, so a number that is not possible is refused, whatever stream it
    comes from

    @return the number of bytes read, 0 at the end of the stream or if an exception was raised
*/
DLLLOCAL inline size_t q_checked_stream_read(InputStream& is, void* ptr, size_t limit, ExceptionSink* xsink) {
    int64 rc = is.read(ptr, static_cast<int64>(limit), xsink);
    if (*xsink) {
        return 0;
    }
    if (rc < 0 || static_cast<uint64_t>(rc) > limit) {
        xsink->raiseException("INPUT-STREAM-ERROR", "%s::read() returned " QLLD " bytes with a limit of " QLLD,
            is.getName(), rc, static_cast<int64>(limit));
        return 0;
    }
    return static_cast<size_t>(rc);
}

#endif
