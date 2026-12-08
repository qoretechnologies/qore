/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreOpenFlags.h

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

#ifndef _QORE_INTERN_QOREOPENFLAGS_H
#define _QORE_INTERN_QOREOPENFLAGS_H

#include <fcntl.h>

//! the access mode bits of open(2) flags: exactly O_RDONLY, O_WRONLY and O_RDWR
/** Library code that derives or validates the access mode of open(2) flags uses this and never O_ACCMODE: musl defines
    O_ACCMODE as (03 | O_SEARCH), and its O_SEARCH is O_PATH, so with it O_PATH (and O_SEARCH and O_EXEC) would be part
    of the access mode (glibc defines O_ACCMODE as 03); a flags value with O_PATH set would then match none of the
    access modes, and be classified as needing no access (qore#8865)
*/
static constexpr int QORE_OPEN_ACCESS_MODE = O_RDONLY | O_WRONLY | O_RDWR;

#endif
