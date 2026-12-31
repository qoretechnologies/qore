/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreNeverDestroyed.h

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

#ifndef _QORE_INTERN_QORENEVERDESTROYED_H
#define _QORE_INTERN_QORENEVERDESTROYED_H

#include "qore/common.h"

#include <utility>

//! the storage of an object with static storage duration that is constructed and never destroyed (qore#8450)
/** Qore code can run while the static objects of the process are destroyed (the Program that a module holds in a
    static object is deleted at exit() and runs the destructors of its objects), and it can use any object of the
    library then: an object that such code can use is never destroyed.

    The object is a member of a union whose destructor does nothing, so it is not destroyed, and it is not allocated:
    a reference bound to the member at namespace scope or in a function is a constant, so that the object is accessed
    by its address with no load, as it was before, and a pointer to it can be constant-initialized.  The constructor
    is constexpr, so that an object whose type has a constexpr constructor (std::mutex) is still constant-initialized.

    @code{.cpp}
static QoreNeverDestroyed<std::mutex> name_lock_storage;
static std::mutex& name_lock = name_lock_storage.value;
    @endcode
*/
template <typename T>
union QoreNeverDestroyed {
    T value;

    template <typename... Args>
    DLLLOCAL constexpr explicit QoreNeverDestroyed(Args&&... args) : value(std::forward<Args>(args)...) {
    }

    DLLLOCAL QoreNeverDestroyed(const QoreNeverDestroyed&) = delete;
    DLLLOCAL QoreNeverDestroyed& operator=(const QoreNeverDestroyed&) = delete;

    //! does not destroy the object
    /** constexpr: a compiler that knows that the destruction is constant does not register the destructor with
        __cxa_atexit().  Without it, clang does so in debug builds, and the first use of such an object in a function
        then takes the lock of the C library's atexit() handlers, for which a child created with fork() waits forever
        if a thread of the parent held it (qore#9941).  gcc leaves the empty destructor out when it optimizes (-Og).
    */
    DLLLOCAL constexpr ~QoreNeverDestroyed() {
    }
};

#endif
