/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePlainElementCopies.h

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

#ifndef _QORE_INTERN_QOREPLAINELEMENTCOPIES_H
#define _QORE_INTERN_QOREPLAINELEMENTCOPIES_H

#include <qore/Qore.h>
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/QoreContainerFreed.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/QoreSharedCopies.h"
#include "qore/intern/qore_thread_intern.h"

//! Copies the elements of a container that is converted to an element type which is a plain list or hash
/** Such an element is copied without its complex types, as its accept filter does (map_get_plain_list(),
    map_get_plain_hash()), but with one table for all elements, which can share their values; the filter then finds
    nothing left to copy
*/
class QorePlainElementCopies {
public:
    DLLLOCAL explicit QorePlainElementCopies(const QoreTypeInfo* ti)
            : list(ti == listTypeInfo || ti == listOrNothingTypeInfo || ti == softListTypeInfo
                || ti == softListOrNothingTypeInfo),
            hash(ti == hashTypeInfo || ti == hashOrNothingTypeInfo) {
    }

    //! Checks the limits of the sandbox for a list or hash with a complex type, and copies it if the type is plain
    /** @return 0 for OK, -1 if an exception was raised; the element is then as it was
    */
    DLLLOCAL int convert(QoreValue& v, ExceptionSink* xsink) {
        // nothing to copy and no limit pending: the usual case for an element type with a declaration of its own
        if (!list && !hash && !limits.pending()) {
            return 0;
        }
        return v.isPointer() && has_complex_type(v.getPtr()) ? convertContainer(v, xsink) : 0;
    }

private:
    QoreSharedCopies shared;
    QoreWalkLimits limits;
    const bool list;
    const bool hash;

    DLLLOCAL int convertContainer(QoreValue& v, ExceptionSink* xsink) {
        // as for the check of the stack in a conversion (qore_check_conversion_stack())
        if (limits.pending() && xsink && !qore_unchecked_conversion && is_valid_qore_thread()
                && limits.check(xsink, "type conversion", 1)) {
            return -1;
        }
        qore_type_t t = v.getType();
        AbstractQoreNode* n = v.getPtr();
        // a container that was freed is no value: the type decides about it
        if ((t == NT_LIST ? list : hash) && !qore_container_is_freed(n, t)) {
            // the element keeps its value if the copy fails (std::bad_alloc)
            v.assign(copy_strip_shared(n, shared));
            n->deref(xsink);
        }
        return 0;
    }
};

#endif
