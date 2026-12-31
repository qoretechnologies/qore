/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTextWork.h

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

#ifndef _QORE_INTERN_QORETEXTWORK_H
#define _QORE_INTERN_QORETEXTWORK_H

#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_thread_intern.h"

//! Checks the limits of the sandbox while a loop adds the elements of a value to a text
/** The same long string can be in a value many times, so the text can be much larger than the value.  The memory of the
    text is charged to the sandbox when it grows, and is found over the limit here.  The limits are looked at when the
    text has grown by CheckBytes, or after CheckElements elements: two comparisons for each element otherwise.
*/
class QoreTextWork {
public:
    DLLLOCAL explicit QoreTextWork(const QoreString& str)
            : str(*qore_string_private::get(str)), next_size(this->str.len + CheckBytes) {
    }

    //! Called before each element is added
    /** @param xsink an exception is raised here if a limit is reached; without one, nothing is checked

        @return true if an exception was raised
    */
    [[gnu::always_inline]] bool check(ExceptionSink* xsink) {
        // the bounds of the format can shorten the text, so that the elements count as well
        return (str.len >= next_size || !--elements) && checkLimits(xsink);
    }

private:
    //! the growth of the text between two checks
    static constexpr size_t CheckBytes = 65536;
    //! the elements between two checks
    static constexpr size_t CheckElements = 4096;

    //! read directly: a call for the length would cost more than the comparisons
    const qore_string_private& str;
    size_t next_size;
    size_t elements = CheckElements;

    //! out of line, so that the loops have only the two comparisons
    DLLLOCAL QORE_INTERN_NOINLINE bool checkLimits(ExceptionSink* xsink) {
        next_size = str.len + CheckBytes;
        elements = CheckElements;
        return xsink && qore_check_walk_limits(xsink, "text of a value", CheckElements);
    }
};

#endif
