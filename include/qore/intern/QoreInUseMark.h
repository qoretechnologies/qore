/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreInUseMark.h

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

#ifndef _QORE_INTERN_QOREINUSEMARK_H
#define _QORE_INTERN_QOREINUSEMARK_H

#include "qore/ExceptionSink.h"

#include <atomic>

//! marks an object of a system class as in use by a call
/** For objects that call Qore code while they work, such as a writer that calls the write() method of a stream: that
    code can call the same object again, and another thread can do so at any time. A lock is no solution for the former,
    as the call would wait for itself, so the second call is refused; see QoreInUseHelper
*/
class QoreInUseMark {
public:
    DLLLOCAL QoreInUseMark() = default;

    QoreInUseMark(const QoreInUseMark&) = delete;
    QoreInUseMark& operator=(const QoreInUseMark&) = delete;

private:
    friend class QoreInUseHelper;

    std::atomic<bool> in_use{false};
};

//! holds the mark of an object for the length of a call
/** The mark is given back when the helper goes out of scope, however the call ends
*/
class QoreInUseHelper {
public:
    //! takes the mark; if another call holds it, an exception is raised, and the caller must return at once
    /** @param m the mark of the object
        @param err the code of the exception
        @param cls the name of the class of the object, for the description of the exception
        @param xsink the exception is raised here
    */
    DLLLOCAL QoreInUseHelper(QoreInUseMark& m, const char* err, const char* cls, ExceptionSink* xsink)
            : QoreInUseHelper(m.in_use, err, cls, xsink) {
    }

    //! for a class in a public header, which has the flag itself
    DLLLOCAL QoreInUseHelper(std::atomic<bool>& in_use, const char* err, const char* cls, ExceptionSink* xsink) {
        bool expected = false;
        if (in_use.compare_exchange_strong(expected, true, std::memory_order_acquire, std::memory_order_relaxed)) {
            mark = &in_use;
            return;
        }
        raise(err, cls, xsink);
    }

    //! gives the mark back if it was taken
    DLLLOCAL ~QoreInUseHelper() {
        if (mark) {
            mark->store(false, std::memory_order_release);
        }
    }

    QoreInUseHelper(const QoreInUseHelper&) = delete;
    QoreInUseHelper& operator=(const QoreInUseHelper&) = delete;

    //! raises the exception for a call that is refused
    DLLLOCAL static void raise(const char* err, const char* cls, ExceptionSink* xsink) {
        xsink->raiseException(err, "another call of this %s object is running; an object of this class can be used by "
            "one call at a time, and not by the methods of the stream that it uses", cls);
    }

    //! returns true if the mark was taken
    DLLLOCAL explicit operator bool() const {
        return mark;
    }

private:
    std::atomic<bool>* mark = nullptr;
};

#endif
