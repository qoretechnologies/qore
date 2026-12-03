/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_dl_error.h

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

#ifndef _QORE_INTERN_QORE_DL_ERROR_H
#define _QORE_INTERN_QORE_DL_ERROR_H

#include <string>

//! the text of a dynamic loader error that gives none
#define QORE_DL_ERROR_NO_TEXT "the dynamic loader gave no error text"

//! Returns the text of an error of the dynamic loader (dlerror()) on one line (qore#8039)
/** The dynamic loader of macOS (dyld) continues its message on indented lines (\c "Referenced from:",
    \c "Expected in:"), which made a module load error or warning a message of several lines, and the lines after the
    first were taken for output of the program by code that reads messages line by line.  The lines are joined with
    \c "; ", each without its leading and trailing whitespace, and empty lines are left out.  A loader that gives no
    text gives QORE_DL_ERROR_NO_TEXT.

    Header-only, so that the native tests can call it (see examples/test/qore/misc/dl-error).

    @param err the text of the error, as dlerror() gives it; may be null
*/
static inline std::string qore_dl_error_one_line(const char* err) {
    std::string rv;
    if (err) {
        const char* p = err;
        while (true) {
            const char* end = p;
            while (*end && *end != '\n') {
                ++end;
            }
            const char* b = p;
            const char* e = end;
            while (b < e && (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\v' || *b == '\f')) {
                ++b;
            }
            while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\v' || e[-1] == '\f')) {
                --e;
            }
            if (e > b) {
                if (!rv.empty()) {
                    rv += "; ";
                }
                rv.append(b, static_cast<size_t>(e - b));
            }
            if (!*end) {
                break;
            }
            p = end + 1;
        }
    }
    if (rv.empty()) {
        rv = QORE_DL_ERROR_NO_TEXT;
    }
    return rv;
}

#endif
