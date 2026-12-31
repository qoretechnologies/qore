/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreObjectPrivateData.h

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

#ifndef _QORE_INTERN_QOREOBJECTPRIVATEDATA_H
#define _QORE_INTERN_QOREOBJECTPRIVATEDATA_H

#include <qore/Qore.h>
#include <qore/AbstractPrivateData.h>

#include <utility>

//! The private data of a Qore object of a public type whose \c destructor() wakes the threads that wait on it
/** The public types (Counter, SmartMutex and RWLock) keep their layout, so what they do for an object whose destructor is
    not run is here: the class makes its private data with this type.  Their \c destructor() does nothing when it is
    called again.

    @see AbstractDestructorPrivateData
*/
template <class T>
class QoreObjectPrivateData final : public T, public AbstractDestructorPrivateData {
public:
    template <typename... Args>
    DLLLOCAL explicit QoreObjectPrivateData(Args&&... args) : T(std::forward<Args>(args)...) {
    }

    //! Does what the destructor does for an object whose destructor is not run (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        this->destructor(xsink);
    }
};

#endif // _QORE_INTERN_QOREOBJECTPRIVATEDATA_H
