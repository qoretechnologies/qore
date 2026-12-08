/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreDiagnosticOutput.h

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

#ifndef _QORE_INTERN_QOREDIAGNOSTICOUTPUT_H
#define _QORE_INTERN_QOREDIAGNOSTICOUTPUT_H

#include <qore/common.h>

#include <cstdarg>
#include <string>

/** @file QoreDiagnosticOutput.h

    The diagnostic lines of the library (the statistics, timings and traces of the IR and native compilation that
    environment variables enable) are written on stderr with one write each.  A line written with fprintf() on the
    unbuffered stderr can reach it in several writes (glibc 2.37 and later format it through a 128 byte buffer, which
    is written each time it is full); the FILE lock keeps other stdio writers out between them, but not the writes
    that do not use stdio, such as those of the \c stderr File of a Qore program, which then split the line in the
    output.  A line is therefore formatted into a buffer first, and the buffer is written with one
    fwrite() under the lock of stderr, which keeps the order of stdio's output.

    A line of up to \c PIPE_BUF bytes written on a pipe reaches the reader whole; a longer one can be split there by
    the writes of other processes or threads.  The functions throw no exception, and each preserves errno.
*/

//! Writes the output of a printf() format on stderr with one write
/** The output is normally a whole line, ending with a newline.  If the output cannot be formatted, nothing is
    written; if its buffer cannot be allocated, it is written with fprintf() (in several writes, if it is long)
*/
DLLLOCAL void qore_stderr_printf(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));

//! Writes the output of a printf() format on stderr with one write; see qore_stderr_printf()
DLLLOCAL void qore_stderr_vprintf(const char* fmt, va_list args) noexcept __attribute__((format(printf, 1, 0)));

//! Writes \a len bytes of \a buf on stderr with one write; preserves errno
DLLLOCAL void qore_stderr_write(const char* buf, size_t len) noexcept;

//! A diagnostic line assembled in parts (a list of values, for example) and written on stderr with one write
/** Each part is appended with printf(); write() writes the line with a newline appended.  A part that cannot be
    appended (its memory cannot be allocated) ends the line with " <truncated>", and later parts are ignored; the
    destructor does not write the line.
*/
class QoreDiagnosticLine {
public:
    DLLLOCAL QoreDiagnosticLine() = default;

    //! Appends the output of a printf() format to the line
    DLLLOCAL void printf(const char* fmt, ...) noexcept __attribute__((format(printf, 2, 3)));

    //! Writes the line and a newline on stderr with one write, and clears it
    DLLLOCAL void write() noexcept;

private:
    std::string line;
    //! true once a part could not be appended
    bool truncated = false;
};

#endif
