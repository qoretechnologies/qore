/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SharedTransform.h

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

#ifndef _QORE_INTERN_SHAREDTRANSFORM_H
#define _QORE_INTERN_SHAREDTRANSFORM_H

#include "qore/ReferenceHolder.h"
#include "qore/Transform.h"
#include "qore/intern/QoreInUseMark.h"

#include <utility>

//! base class of the library's transforms, which can be given to several streams
/** The streams can be used in different threads, and a transform keeps a state for its data, so a call that is made
    while another one runs is refused
*/
class SharedTransform : public Transform {
public:
    //! calls apply(); raises \c STREAM-IN-USE-ERROR if another call runs
    DLLLOCAL std::pair<int64, int64> applyShared(const void* src, int64 srcLen, void* dst, int64 dstLen,
            ExceptionSink* xsink) {
        QoreInUseHelper call(mark, "STREAM-IN-USE-ERROR", "Transform", xsink);
        return call ? apply(src, srcLen, dst, dstLen, xsink) : std::pair<int64, int64>(0, 0);
    }

private:
    QoreInUseMark mark;
};

//! the transform that a stream uses
class StreamTransform {
public:
    //! takes the reference of the caller
    DLLLOCAL explicit StreamTransform(Transform* t) : t(t), shared(dynamic_cast<SharedTransform*>(t)) {
    }

    //! as Transform::apply()
    /** A transform of a binary module's own class has no mark; it is called as it is
    */
    DLLLOCAL std::pair<int64, int64> apply(const void* src, int64 srcLen, void* dst, int64 dstLen,
            ExceptionSink* xsink) {
        return shared ? shared->applyShared(src, srcLen, dst, dstLen, xsink)
            : t->apply(src, srcLen, dst, dstLen, xsink);
    }

private:
    SimpleRefHolder<Transform> t;
    //! the same object, if it is one of the library's
    SharedTransform* shared;
};

#endif // _QORE_INTERN_SHAREDTRANSFORM_H
